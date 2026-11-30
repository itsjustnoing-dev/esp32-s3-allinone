#pragma once
#include <stdbool.h>
#include "input.h"

void ui_init(bool sd_ok);
void ui_handle(input_event_t ev);
void ui_tick(void);
void ui_background(void);   // auto-next song + Bluetooth remote (for screens with their own loop)
int ui_volume(int delta);   // change the volume, returns the new value        // call every loop: auto-next, periodic redraw
