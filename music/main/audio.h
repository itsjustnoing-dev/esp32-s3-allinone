#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "library.h"

typedef enum { PLAYER_STOPPED, PLAYER_PLAYING, PLAYER_PAUSED, PLAYER_LOADING } player_state_t;

typedef struct {
    player_state_t state;
    int song_index;          // -1 if nothing loaded
    uint32_t pos_frames;     // current position
    uint32_t total_frames;   // 0 if unknown
    int sample_rate;
    bool exact_length;
    char info[48];
    char title[64];          // from tags, may be empty
    char artist[64];
    char error[48];
} audio_status_t;

void audio_init(int volume);
#define AUDIO_EXTERNAL (-2)           // song_index while a video soundtrack plays
void audio_play(int song_index);
void audio_play_at(int song_index, uint32_t ms);
void audio_seek_ms(uint32_t ms);       // jump to a spot in the song
void audio_set_speed(float s);         // 0.2 .. 2 (1 = normal), same pitch
float audio_get_speed(void);   // start at a position      // start a song from the beginning
void audio_play_file(const char *path, song_kind_t kind); // play any file (video soundtracks)
void audio_toggle_pause(void);        // play/pause (restarts a stopped song)
void audio_stop(void);                // stop and go back to 00:00
void audio_set_volume(int volume);    // 0..100
void audio_set_loop(bool loop);
void audio_get_status(audio_status_t *out);
bool audio_take_finished(void);       // true once each time a song ends on its own
float audio_level(void);              // 0..1 recent loudness (for the visualizer)
