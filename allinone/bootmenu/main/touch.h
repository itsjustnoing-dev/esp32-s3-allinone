// XPT2046 touch screen: only reading taps here. The setup (calibration) is done in Games > Paint.
#pragma once
#include <stdbool.h>
bool touch_init(void);                 // call after lcd_init() and nvs_flash_init()
bool touch_tap(int *x, int *y);        // true once when a finger is lifted after a tap
bool touch_read(int *x, int *y);       // true while pressed (screen pixels)
bool touch_ready(void);                // calibrated and switched on
bool touch_wants_setup(void);          // somebody touches the screen, but it was never set up
void touch_reload(void);               // read the on/off switch again (after Settings)
int touch_chip_check(void);            // Pin check: the touch chip answers (-1 = no)
