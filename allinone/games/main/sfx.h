#pragma once
#include <stdbool.h>

void sfx_init(void);
void sfx_tone(int freq_hz, int ms);              // short beep, doesn't block
void sfx_play(const int *notes);                 // {freq, ms, freq, ms, ..., 0} little jingle
void sfx_set_enabled(bool on);
bool sfx_enabled(void);

// Music engines: fill buf with `frames` stereo samples (L, R, L, R...) at SFX_RATE. NULL = back to beeps.
#include <stdint.h>
#define SFX_RATE 22050
typedef void (*sfx_render_t)(int16_t *buf, int frames);
void sfx_set_render(sfx_render_t r);

// The microphone (only the ESP32-P4 board has one). Read gives stereo samples at SFX_RATE, both sides the same.
bool sfx_mic_on(bool on);
int sfx_mic_read(int16_t *stereo, int frames);   // waits a little; returns how many

// Ready-made sounds
#define SFX_MOVE()   sfx_tone(660, 15)
#define SFX_SELECT() sfx_tone(880, 40)
#define SFX_HIT()    sfx_tone(440, 30)
#define SFX_POINT()  sfx_tone(1046, 50)
extern const int SFX_WIN[];
extern const int SFX_LOSE[];
extern const int SFX_LEVEL[];
