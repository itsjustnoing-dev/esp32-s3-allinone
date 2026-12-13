#pragma once

typedef enum { KIND_MP3, KIND_WAV, KIND_MIDI, KIND_FLAC, KIND_M4A } song_kind_t;

typedef struct {
    char *name;      // file name without extension (for display)
    char *path;      // full path on the SD card
    song_kind_t kind;
} song_t;

int library_scan(void);           // returns number of songs found
int library_count(void);
const song_t *library_get(int index);
const char *library_kind_name(song_kind_t kind);
int library_count_kind(song_kind_t kind);
