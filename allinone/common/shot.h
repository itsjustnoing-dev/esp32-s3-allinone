// Screenshots: hold MENU (START) + MODE (SELECT) together for about 1 second in any app.
// The screen flashes, it beeps, and the picture is saved as a PNG in /sd/pictures/screenshots
// (the Media Player shows it in Pictures).
#pragma once
#include <stdbool.h>
#include <stdint.h>

// Call every input poll with the (debounced) states of the MENU and MODE buttons.
// A single press is reported a moment later (or when the button is let go), so pressing both together
// makes a screenshot instead of opening a menu.
// Returns 0 = nothing, 1 = MENU was pressed, 2 = MODE was pressed.
int shot_pair(int64_t now_ms, bool menu_down, bool mode_down);

// true while both are held (a screenshot is coming or was just taken): the app should ignore them
bool shot_combo_active(void);

// take a screenshot now (also used by the test mode)
bool shot_take(void);

// weak hook: an app that mounts the SD card only when needed returns its mount result here
bool shot_sd(void);
