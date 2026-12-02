// "How to play" cards (help.c)
#pragma once
#include <stdint.h>
const char *help_text(const char *name);               // NULL = no card for this one
void help_show(const char *name, uint16_t color);      // over the current screen, waits for a press
void help_first_time(const char *name, uint16_t color);// only the very first time
extern const char *help_current;                       // the game that runs now (for the pause menu)
extern uint16_t help_color;
