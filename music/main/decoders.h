#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "library.h"

typedef struct {
    int sample_rate;
    uint64_t total_frames;   // 0 if unknown
    bool exact_length;       // false = estimated (e.g. VBR MP3 without header)
    char info[48];           // e.g. "MP3 320 kbps 44.1 kHz"
    char title[64];          // from MP3 tags (empty if none)
    char artist[64];
} decoder_info_t;

// Open a song. Returns false on error (message in err).
// Open a file by path + kind (used for video soundtracks)
bool decoder_open_path(const char *path, song_kind_t kind, decoder_info_t *info, char *err, int err_len);
bool decoder_open(const song_t *song, decoder_info_t *info, char *err, int err_len);
// Decode up to max_frames stereo frames (interleaved L,R int16). Returns frames, 0 at end.
int decoder_read(int16_t *out, int max_frames);
void decoder_close(void);
uint64_t decoder_seek_ms(uint32_t ms);
bool decoder_is_midi(void);
void decoder_set_midi_tempo(double t);   // MIDI speed (1 = normal)   // jump to a position (returns the frame it landed on)
