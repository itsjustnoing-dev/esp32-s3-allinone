// Emoji in text: 1402 little pictures from Google's Noto Color Emoji (SIL Open Font License, see emoji/OFL.txt),
// kept in flash (end of the "launcher" slot, made by emoji/make_emoji.py, flashed with the Station).
// Every program's gfx.c draws them inside normal text, so song names, AI answers, web pages... can show 😀.
#pragma once
#include <stdbool.h>
#include <stdint.h>

// the next character of UTF-8 text (any length). It also eats what only changes an emoji's look
// (variation selector, skin tone) and the extra parts of joined emoji (👨‍👩‍👧 shows the first one).
uint32_t emo_next(const char **s);

bool emo_is(uint32_t cp);              // there is a picture for this character
// draw it with its top-left corner at x, y, size x size pixels (scaled from 16 x 16)
// into fb (screen format: RGB565 with the bytes swapped), fbw x fbh pixels big
void emo_draw(uint16_t *fb, int fbw, int fbh, int x, int y, uint32_t cp, int size);

// a look-alike that the fonts have (’ -> ', “ -> ", – -> -, … -> ., ...) or 0
uint32_t emo_plain(uint32_t cp);

int emo_count(void);                   // how many pictures there are (0 = the emoji file is missing)
uint32_t emo_at(int i);                // the character of picture i (sorted)
