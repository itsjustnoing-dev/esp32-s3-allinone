#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>

// Reads .mp4 / .m4a files: finds where every picture and every bit of sound is in the file.
// The H.264 picture decoder and the AAC sound decoder are only there on the ESP32-P4 board (HAVE_MP4).
#include "sdkconfig.h"
// (Programs that only borrow decoders.c for sounds, like the home screen, leave the big decoders out.)
#if CONFIG_IDF_TARGET_ESP32P4 && __has_include("esp_h264_dec_sw.h") && __has_include("esp_aac_dec.h")
#define HAVE_MP4 1
#endif

typedef struct {
    uint32_t n;            // how many samples (= pictures, or little blocks of sound)
    uint32_t *off, *size;  // where each one is in the file
    uint32_t *time;        // when it starts, in 1/timescale seconds (n + 1 of them: the last one = the end)
    uint8_t *key;          // pictures only: 1 = a complete picture (you can start here). NULL = all of them
    uint32_t timescale;
    // pictures
    int w, h;              // the size to show
    int profile;           // 66 = baseline (the only kind this board can play), 77 = main, 100 = high
    bool cabac, bframes_profile;
    int nal_len;           // how long the length numbers in the file are (1..4)
    uint8_t *sps_pps;      // the decoder's start information, ready to use
    int sps_pps_len;
    // sound
    int rate, channels;
    int aot;               // 2 = normal AAC, 5 / 29 = AAC+ (HE-AAC)
} mp4_track_t;

typedef struct {
    FILE *f;
    mp4_track_t video, audio;   // n == 0: not in this file
    char title[64], artist[64];
} mp4_t;

// want_video / want_audio: only read the lists that are needed. NULL = not OK (why is in err).
mp4_t *mp4_open(const char *path, bool want_video, bool want_audio, char *err, int err_len);
void mp4_close(mp4_t *m);
const char *mp4_video_problem(const mp4_track_t *v);        // NULL = this board can play it
int mp4_at(const mp4_track_t *t, double seconds);           // the sample that plays at this time
double mp4_time(const mp4_track_t *t, int i);               // when sample i starts (seconds)
int mp4_key_before(const mp4_track_t *t, int i);            // the last complete picture at or before i
int mp4_key_after(const mp4_track_t *t, int i);             // the first complete picture at or after i (-1 = none)
// picture i, ready for the decoder (malloc'ed, the caller frees it)
uint8_t *mp4_read_picture(mp4_t *m, int i, int *len);

#ifdef HAVE_MP4
// the H.264 decoder: one picture in, a screen picture out (fitted in out_w x out_h with black bars)
typedef struct h264_player h264_player_t;
h264_player_t *h264_open(void);
void h264_close(h264_player_t *p);
// out = NULL: only decode (to catch up / after a jump). true = there is a new picture
bool h264_picture(h264_player_t *p, uint8_t *data, int len, const mp4_track_t *t, uint16_t *out, int out_w, int out_h);
#endif
