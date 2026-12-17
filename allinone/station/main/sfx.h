#pragma once
#include <stdbool.h>
#include <stdint.h>

void sfx_init(void);
void sfx_tone(int freq_hz, int ms);              // short beep, doesn't block
void sfx_play(const int *notes);                 // {freq, ms, freq, ms, ..., 0} little jingle
void sfx_set_enabled(bool on);
bool sfx_enabled(void);

// music (the radio): takes over the speaker at this many Hz, the beeps are quiet then. 0 = done
void sfx_stream(int rate);
void sfx_stream_write(const int16_t *stereo, int frames);

// Ready-made sounds
#define SFX_MOVE()   sfx_tone(660, 15)
#define SFX_SELECT() sfx_tone(880, 40)
#define SFX_HIT()    sfx_tone(440, 30)
#define SFX_POINT()  sfx_tone(1046, 50)
extern const int SFX_WIN[];
extern const int SFX_LOSE[];
extern const int SFX_LEVEL[];
