// XPT2046 resistive touch (shares the screen's SPI wires, own CS = GPIO16).
#pragma once
#include <stdbool.h>

bool touch_init(void);                 // call after lcd_init()
bool touch_read(int *x, int *y);       // true while pressed; x, y = screen pixels (needs the setup)
bool touch_raw(int *rx, int *ry);      // true while pressed; raw 0..4095 values
bool touch_calibrated(void);
bool touch_enabled(void);              // calibrated and not switched off
void touch_set_off(bool off);          // "I don't use touch" (saved)
bool touch_is_off(void);
bool touch_setup(void);                // tap-the-crosses setup screen (true = done)

// Taps for menus: returns true once when a finger is lifted after a short tap.
bool touch_tap(int *x, int *y);
