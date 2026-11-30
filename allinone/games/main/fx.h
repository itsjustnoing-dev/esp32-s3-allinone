// Little sound-effects mixer for the newer games: many sounds at once (made from math, no files).
#pragma once
#include <stdbool.h>

enum {
    FX_DIG, FX_BREAK, FX_PLACE, FX_JUMP, FX_STEP, FX_POP, FX_BOOM, FX_SPLAT, FX_THUD,
    FX_SWOOSH, FX_ZAP, FX_CLICK, FX_MATCH, FX_DING, FX_BAD, FX_SPARK, FX_SIZZLE, FX_SPLASH,
    FX_COUNT
};

void fx_start(void);                              // take over the speaker (call when the game starts)
void fx_stop(void);                               // give it back (beeps work again)
void fx_play(int type);
void fx_playv(int type, float vol, float pitch);  // pitch 1 = normal, 2 = one octave up
void fx_hum(int id, float freq, float vol, int wave); // id 0..3: a tone that keeps going (vol 0 = off); wave 0 sine, 1 square, 2 buzz
