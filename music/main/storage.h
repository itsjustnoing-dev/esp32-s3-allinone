#pragma once
#include <stdbool.h>

typedef struct {
    int volume;      // 0..100
    bool loop;       // repeat current song
    bool autoplay;   // go to the next song when one ends
    bool shuffle;    // next song is random
    bool bluetooth;  // phone/PC remote (BLE)
    int eq;          // sound enhancer preset (enhance.h)
    bool mono;       // one speaker: mix left + right
    bool hands;      // hand gestures in front of the camera board control the music
} settings_t;

bool storage_mount_sd(void);
void storage_settings_load(settings_t *s);
void storage_settings_save(const settings_t *s);
