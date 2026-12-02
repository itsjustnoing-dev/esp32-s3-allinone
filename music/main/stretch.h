// Playback speed (0.2x ... 2x) without changing the pitch. See stretch.c.
#pragma once
#include <stdint.h>
#include <stdbool.h>
void stretch_reset(void);                 // a new song / a jump: forget the old sound
int stretch_unused(void);                 // song frames read ahead but not played
void stretch_set_speed(float s);
float stretch_speed(void);
// n frames (stereo) at the new speed; read_fn gives the song's own frames. consumed = how far the song moved.
int stretch_process(int16_t *out, int n, int (*read_fn)(int16_t *, int), int *consumed);
