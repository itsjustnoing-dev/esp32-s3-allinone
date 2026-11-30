// Little synthesizer: drums, voices and instruments, all made from math (no recorded sounds).
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "sfx.h"

#define SYN_FS SFX_RATE

typedef enum {
    // electronic drums
    INS_KICK, INS_SNARE, INS_CLAP, INS_HAT, INS_OPEN, INS_TOM, INS_COWBELL,
    // band drums
    INS_RKICK, INS_RSNARE, INS_RHAT, INS_CRASH,
    // beatbox (voice) drums
    INS_V_BOOM, INS_V_KAH, INS_V_TSS, INS_V_CH, INS_V_HEY,
    // 8-bit drums
    INS_C_KICK, INS_C_SNARE, INS_C_HAT, INS_C_BLIP,
    // instruments with notes
    INS_BASS, INS_LEAD, INS_PIANO, INS_GUITAR, INS_ORGAN, INS_STRINGS, INS_FLUTE, INS_MARIMBA, INS_PLUCKBASS,
    INS_OOH, INS_AAH, INS_EEH, INS_ROBOT,
    INS_C_TRI, INS_C_PULSE, INS_C_SQUARE, INS_C_ARP, INS_C_LASER,
    INS_COUNT
} ins_t;

typedef struct {
    bool on;
    uint8_t ins;
    uint8_t stage;          // 0 attack, 1 decay/sustain, 2 release
    float env, sus, atk, dk, rk, gain;
    float ph, ph2, ph3, f, f0, fenv, fenv_k, idx;
    float lp, lp2, hp;
    float fc[9], fs[6];     // formant filters (voices)
    int t, gate;            // samples since start; samples until release (-1 = hold until sv_release)
    float *ks;              // string for the guitar sounds
    int ks_len, ks_pos;
    uint32_t noise;
} svoice_t;

const char *syn_name(int ins);                 // "Piano"...
bool syn_is_drum(int ins);
float syn_note_freq(int midi);                 // 60 = middle C
void sv_start(svoice_t *v, int ins, float freq, int gate_samples);
void sv_release(svoice_t *v);
float sv_sample(svoice_t *v);                  // one sample, about -1..1
static inline int16_t syn_out(float mix)       // soft limiter -> 16 bit
{
    mix = mix / (1.0f + (mix < 0 ? -mix : mix) * 0.35f);
    int s = (int)(mix * 22000);
    return s > 32767 ? 32767 : s < -32768 ? -32768 : (int16_t)s;
}

// Shared WAV writer helpers (stereo 16-bit at SYN_FS)
#include <stdio.h>
void wav_begin(FILE *f);
void wav_end(FILE *f, uint32_t frames);
