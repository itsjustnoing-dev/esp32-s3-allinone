// Retro Games: a console + game picker (the games are on the SD card, roms/<console>/)
#pragma once
#include <stdint.h>
// returns the player to start (its flash partition: "retro-core" or "gwenesis"), or NULL = back
const char *retro_app(uint16_t accent);
