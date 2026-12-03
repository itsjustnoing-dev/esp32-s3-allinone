// Our logo: four colored rounded squares (like the Start button) + the word "Sparky" in colored letters.
#pragma once
#include <stdbool.h>

void logo_mark(int cx, int cy, int size);    // only the four squares, size = one square
void logo_draw(int cx, int top, bool big);   // squares + word, centered on cx (big: about 44 px high)
