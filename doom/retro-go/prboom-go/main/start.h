// Our own DOOM start screen (see start.c)
#pragma once
#include <stdbool.h>
// Shows the games in folder. true = one was picked: *iwad (and *pwad for a mod, else NULL) are set.
// false = the player wants to go back to the Boot Manager.
bool doom_start_screen(const char *folder, bool (*is_iwad)(const char *), const char **iwad, const char **pwad);
