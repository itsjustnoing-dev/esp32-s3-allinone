// Tiny country flags, 20 x 15 pixels at most (flags.c is made by make_flags.py)
#pragma once
#include <stdbool.h>
#include <stdint.h>
bool flag_draw(const char *code, int x, int y);   // "BE", "US"... false = no flag for this code
