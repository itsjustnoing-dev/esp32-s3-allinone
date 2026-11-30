// Sound enhancer for the small speaker + a frequency analyzer for the visualizer. See enhance.c.
#pragma once
#include <stdint.h>
#include <stdbool.h>

enum { EQ_OFF = 0, EQ_SPEAKER, EQ_BASS, EQ_VOICE, EQ_PARTY, EQ_PRESETS };
#define EQ_BANDS 8

void eq_set_preset(int p);
int eq_get_preset(void);
const char *eq_preset_name(int p);
void eq_set_mono(bool on);              // mix left + right (for one speaker)
bool eq_get_mono(void);
void eq_set_rate(int sample_rate);
void eq_process(int16_t *stereo, int frames, float volume);   // volume 0..1
void eq_bands(float *out8);             // 8 levels 0..1, low to high (for the visualizer)
