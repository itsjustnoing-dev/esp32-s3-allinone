#include "synth.h"
#include <math.h>
#include <string.h>
#include "esp_heap_caps.h"

#define FS ((float)SYN_FS)
#define TAB 1024

static float sintab[TAB + 1];

static inline float fsin(float ph)   // ph = 0..1
{
    float p = ph * TAB;
    int i = (int)p;
    float fr = p - i;
    i &= TAB - 1;
    return sintab[i] + (sintab[i + 1] - sintab[i]) * fr;
}

static inline float wrap(float p) { return p >= 1.0f ? p - (int)p : p; }

static inline float rnd_noise(svoice_t *v)
{
    v->noise ^= v->noise << 13;
    v->noise ^= v->noise >> 17;
    v->noise ^= v->noise << 5;
    return (int32_t)v->noise / 2147483648.0f;
}

static float k_of(float seconds) { return seconds <= 0 ? 0 : expf(-1.0f / (seconds * FS)); }

static const char *names[INS_COUNT] = {
    "Kick", "Snare", "Clap", "HiHat", "Open hat", "Tom", "Cowbell",
    "Kick", "Snare", "HiHat", "Crash",
    "Boom", "Kah", "Tss", "Ch", "Hey!",
    "Kick", "Snare", "Hat", "Blip",
    "Synth bass", "Synth lead", "Piano", "Guitar", "Organ", "Strings", "Flute", "Marimba", "Bass guitar",
    "Ooh", "Aah", "Eeh", "Robot",
    "Triangle", "Pulse", "Square", "Arpeggio", "Laser",
};

const char *syn_name(int ins) { return ins >= 0 && ins < INS_COUNT ? names[ins] : "?"; }
bool syn_is_drum(int ins) { return ins < INS_BASS; }
float syn_note_freq(int midi) { return 440.0f * powf(2.0f, (midi - 69) / 12.0f); }

// formant filter: a resonator around f with bandwidth bw
static void formant(svoice_t *v, int k, float f, float bw, float g)
{
    float r = expf(-3.14159f * bw / FS);
    v->fc[k * 3] = 2 * r * cosf(6.2832f * f / FS);
    v->fc[k * 3 + 1] = -r * r;
    v->fc[k * 3 + 2] = (1 - r) * g;
}

static void vowel(svoice_t *v, float f1, float f2, float f3)
{
    formant(v, 0, f1, 80, 1.0f);
    formant(v, 1, f2, 100, 0.6f);
    formant(v, 2, f3, 140, 0.3f);
    memset(v->fs, 0, sizeof(v->fs));
}

static float formants(svoice_t *v, float x)
{
    float out = 0;
    for (int k = 0; k < 3; k++)
    {
        float *s = &v->fs[k * 2], *c = &v->fc[k * 3];
        float y = c[2] * x + c[0] * s[0] + c[1] * s[1];
        s[1] = s[0];
        s[0] = y;
        out += y;
    }
    return out;
}

void sv_start(svoice_t *v, int ins, float freq, int gate)
{
    if (!sintab[1])
        for (int i = 0; i <= TAB; i++) sintab[i] = sinf(6.2832f * i / TAB);
    uint32_t nz = v->noise ? v->noise : 0x9E3779B9u;
    float *ks = v->ks;
    memset(v, 0, sizeof(*v));
    v->noise = nz;
    v->ks = ks;
    v->on = true;
    v->ins = ins;
    v->f = freq;
    v->gate = gate;
    v->env = 1;
    v->stage = 1;
    v->gain = 1;
    float dec = 0.2f;     // how long the sound fades (sus = 0) or settles to sus
    float rel = 0.05f;    // how fast it stops after the note ends
    float atk = 0;
    switch (ins)
    {
    case INS_KICK: dec = 0.16f; v->f0 = 48; v->fenv = 110; v->fenv_k = k_of(0.03f); v->gain = 1.05f; break;
    case INS_SNARE: dec = 0.10f; v->fenv = 1; v->fenv_k = k_of(0.04f); v->gain = 0.65f; break;
    case INS_CLAP: dec = 0.12f; v->gain = 0.6f; break;
    case INS_HAT: dec = 0.025f; v->gain = 0.3f; break;
    case INS_OPEN: dec = 0.22f; v->gain = 0.3f; break;
    case INS_TOM: dec = 0.22f; v->f0 = 105; v->fenv = 90; v->fenv_k = k_of(0.08f); v->gain = 0.65f; break;
    case INS_COWBELL: dec = 0.11f; v->gain = 0.35f; break;
    case INS_RKICK: dec = 0.22f; v->f0 = 55; v->fenv = 70; v->fenv_k = k_of(0.015f); v->gain = 1.0f; break;
    case INS_RSNARE: dec = 0.18f; v->fenv = 1; v->fenv_k = k_of(0.03f); v->gain = 0.7f; break;
    case INS_RHAT: dec = 0.05f; v->gain = 0.3f; break;
    case INS_CRASH: dec = 0.9f; v->gain = 0.3f; break;
    case INS_V_BOOM: dec = 0.22f; v->f0 = 70; v->fenv = 90; v->fenv_k = k_of(0.05f); vowel(v, 300, 650, 2400); v->gain = 0.35f; break;
    case INS_V_KAH: dec = 0.09f; vowel(v, 800, 1200, 2600); v->gain = 2.5f; break;
    case INS_V_TSS: dec = 0.09f; v->gain = 0.35f; atk = 0.004f; break;
    case INS_V_CH: dec = 0.04f; v->gain = 0.4f; break;
    case INS_V_HEY: dec = 0.16f; v->f0 = 260; v->fenv = 70; v->fenv_k = k_of(0.1f); vowel(v, 450, 1900, 2600); v->gain = 0.5f; break;
    case INS_C_KICK: dec = 0.12f; v->f0 = 40; v->fenv = 180; v->fenv_k = k_of(0.025f); v->gain = 0.55f; break;
    case INS_C_SNARE: dec = 0.09f; v->gain = 0.4f; break;
    case INS_C_HAT: dec = 0.025f; v->gain = 0.25f; break;
    case INS_C_BLIP: dec = 0.07f; v->f0 = 600; v->fenv = 1; v->gain = 0.3f; break;
    case INS_BASS: dec = 0.32f; v->fenv = 1; v->fenv_k = k_of(0.09f); v->gain = 0.6f; break;
    case INS_LEAD: dec = 0.25f; v->sus = 0.45f; v->fenv = 1; v->fenv_k = k_of(0.09f); v->gain = 0.35f; atk = 0.003f; break;
    case INS_PIANO: dec = 0.9f; rel = 0.12f; v->idx = 1.6f; v->fenv_k = k_of(0.25f); v->gain = 0.55f; break;
    case INS_GUITAR:
    case INS_PLUCKBASS:
    {
        dec = ins == INS_GUITAR ? 1.4f : 0.9f;
        rel = 0.08f;
        v->gain = ins == INS_GUITAR ? 0.7f : 0.9f;
        int len = (int)(FS / (freq > 30 ? freq : 30));
        if (len > 760) len = 760;
        if (!v->ks) v->ks = heap_caps_malloc(768 * sizeof(float), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        if (v->ks)
        {
            v->ks_len = len;
            float prev = 0;
            for (int i = 0; i < len; i++)   // a pluck = a burst of noise (a bit softer for the bass)
            {
                float n = rnd_noise(v);
                prev += (n - prev) * (ins == INS_GUITAR ? 0.7f : 0.35f);
                v->ks[i] = prev;
            }
        }
        break;
    }
    case INS_ORGAN: dec = 0.3f; v->sus = 0.75f; rel = 0.06f; atk = 0.004f; v->gain = 0.3f; break;
    case INS_STRINGS: dec = 0.5f; v->sus = 0.8f; rel = 0.35f; atk = 0.12f; v->gain = 0.32f; break;
    case INS_FLUTE: dec = 0.3f; v->sus = 0.75f; rel = 0.1f; atk = 0.05f; v->gain = 0.45f; break;
    case INS_MARIMBA: dec = 0.35f; v->gain = 0.6f; break;
    case INS_OOH: dec = 0.4f; v->sus = 0.75f; rel = 0.25f; atk = 0.06f; vowel(v, 320, 700, 2500); v->gain = 0.35f; break;
    case INS_AAH: dec = 0.4f; v->sus = 0.75f; rel = 0.25f; atk = 0.06f; vowel(v, 760, 1150, 2800); v->gain = 1.2f; break;
    case INS_EEH: dec = 0.4f; v->sus = 0.75f; rel = 0.25f; atk = 0.06f; vowel(v, 300, 2200, 3000); v->gain = 0.45f; break;
    case INS_ROBOT: dec = 0.3f; v->sus = 0.7f; rel = 0.05f; atk = 0.01f; vowel(v, 650, 1100, 2500); v->gain = 1.1f; break;
    case INS_C_TRI: dec = 0.3f; v->sus = 0.6f; rel = 0.03f; v->gain = 0.6f; break;
    case INS_C_PULSE: dec = 0.25f; v->sus = 0.5f; rel = 0.03f; v->gain = 0.25f; break;
    case INS_C_SQUARE: dec = 0.25f; v->sus = 0.5f; rel = 0.03f; v->gain = 0.22f; break;
    case INS_C_ARP: dec = 0.35f; v->sus = 0.4f; rel = 0.03f; v->gain = 0.22f; break;
    case INS_C_LASER: dec = 0.2f; v->fenv = 1; v->fenv_k = k_of(0.06f); v->gain = 0.25f; break;
    }
    v->dk = k_of(dec);
    v->rk = k_of(rel);
    if (atk > 0) { v->stage = 0; v->env = 0; v->atk = 1.0f / (atk * FS); }
}

void sv_release(svoice_t *v)
{
    if (v->on && v->stage < 2) v->stage = 2;
}

static float square(float ph, float duty) { return ph < duty ? 1.0f : -1.0f; }

float sv_sample(svoice_t *v)
{
    if (!v->on) return 0;
    float s = 0;
    switch (v->ins)
    {
    case INS_KICK: case INS_TOM: case INS_RKICK:
    {
        float f = v->f0 + v->fenv;
        v->fenv *= v->fenv_k;
        v->ph = wrap(v->ph + f / FS);
        s = fsin(v->ph) * (v->ins == INS_TOM ? 1.0f : 1.1f);
        if (v->t < 40) s += rnd_noise(v) * (v->ins == INS_RKICK ? 0.5f : 0.3f);
        break;
    }
    case INS_SNARE: case INS_RSNARE:
    {
        v->ph = wrap(v->ph + (v->ins == INS_SNARE ? 185.0f : 200.0f) / FS);
        float n = rnd_noise(v), hpn = n - v->lp;
        v->lp = n;
        s = fsin(v->ph) * 0.55f * v->fenv + hpn * (v->ins == INS_SNARE ? 0.45f : 0.6f);
        v->fenv *= v->fenv_k;
        break;
    }
    case INS_CLAP:
    {
        float n = rnd_noise(v);
        v->lp += (n - v->lp) * 0.35f;
        float bp = v->lp - v->hp;
        v->hp += (v->lp - v->hp) * 0.08f;
        int ms = v->t * 1000 / SYN_FS;
        s = bp * 2.2f * ((ms < 30) ? ((ms % 10) < 3 ? 1.0f : 0.25f) : 1.0f);
        break;
    }
    case INS_HAT: case INS_OPEN: case INS_RHAT: case INS_V_TSS: case INS_V_CH:
    {
        float n = rnd_noise(v), hpn = n - v->lp;
        v->lp += (n - v->lp) * (v->ins == INS_V_CH ? 0.3f : 0.6f);
        s = hpn * 0.7f;
        if (v->ins == INS_V_TSS) { v->lp2 += (s - v->lp2) * 0.5f; s = v->lp2 * 1.4f; }   // "tss" is softer
        break;
    }
    case INS_CRASH:
    {
        float n = rnd_noise(v), hpn = n - v->lp;
        v->lp += (n - v->lp) * 0.5f;
        v->ph = wrap(v->ph + 3170.0f / FS);
        v->ph2 = wrap(v->ph2 + 4630.0f / FS);
        s = hpn * 0.6f + (square(v->ph, 0.5f) + square(v->ph2, 0.5f)) * 0.08f;
        break;
    }
    case INS_COWBELL:
        v->ph = wrap(v->ph + 562.0f / FS);
        v->ph2 = wrap(v->ph2 + 845.0f / FS);
        s = (square(v->ph, 0.5f) + square(v->ph2, 0.5f)) * 0.3f;
        v->lp += (s - v->lp) * 0.5f;
        s = v->lp;
        break;
    case INS_V_BOOM: case INS_V_HEY:
    {
        float f = v->f0 + v->fenv;
        v->fenv *= v->fenv_k;
        v->ph = wrap(v->ph + f / FS);
        float src = v->ph * 2 - 1 + rnd_noise(v) * 0.15f;
        s = formants(v, src) * (v->ins == INS_V_BOOM ? 1.4f : 1.0f);
        if (v->ins == INS_V_BOOM && v->t < 200) s += rnd_noise(v) * 0.3f;   // the "b"
        break;
    }
    case INS_V_KAH:
    {
        float src = rnd_noise(v) * (v->t < 300 ? 1.0f : 0.5f);
        s = formants(v, src) * 1.3f;
        break;
    }
    case INS_C_KICK: case INS_C_LASER:
    {
        float f = v->ins == INS_C_KICK ? v->f0 + v->fenv : v->f * (0.4f + 1.6f * v->fenv);
        v->fenv *= v->fenv_k;
        v->ph = wrap(v->ph + f / FS);
        s = square(v->ph, 0.5f);
        break;
    }
    case INS_C_SNARE: case INS_C_HAT:
    {
        // "8-bit" noise: a new random value only every few samples
        int hold = v->ins == INS_C_SNARE ? 3 : 1;
        if (v->t % hold == 0) v->lp = rnd_noise(v) > 0 ? 1.0f : -1.0f;
        s = v->lp;
        break;
    }
    case INS_C_BLIP:
        v->ph = wrap(v->ph + (v->f0 + v->t * 0.08f) / FS);
        s = square(v->ph, 0.5f);
        break;
    case INS_BASS:
    {
        v->ph = wrap(v->ph + v->f / FS);
        float cut = 0.04f + 0.25f * v->fenv;
        v->fenv *= v->fenv_k;
        v->lp += ((v->ph * 2 - 1) - v->lp) * cut;
        s = v->lp * 1.3f;
        break;
    }
    case INS_LEAD:
    {
        v->ph = wrap(v->ph + v->f / FS);
        v->ph2 = wrap(v->ph2 + v->f * 1.005f / FS);
        float sq = (square(v->ph, 0.5f) + square(v->ph2, 0.5f)) * 0.5f;
        v->lp += (sq - v->lp) * (0.12f + 0.3f * v->fenv);
        v->fenv *= v->fenv_k;
        s = v->lp * 0.8f;
        break;
    }
    case INS_PIANO:
    {
        // FM: a sine that wobbles another sine; the wobble fades = bright hit, soft tail
        v->ph2 = wrap(v->ph2 + v->f / FS);
        v->ph = wrap(v->ph + v->f / FS);
        float m = fsin(v->ph2) * v->idx;
        v->idx *= v->fenv_k > 0 ? v->fenv_k : 1;
        s = fsin(wrap(v->ph + m * 0.16f + 1.0f)) * 0.8f + fsin(wrap(v->ph * 2)) * 0.15f * v->env;
        break;
    }
    case INS_GUITAR: case INS_PLUCKBASS:
    {
        if (!v->ks || !v->ks_len) { v->on = false; return 0; }
        // Karplus-Strong: a looping delay that gets smoother = a plucked string
        int i = v->ks_pos, j = (i + 1) % v->ks_len;
        float out = v->ks[i];
        v->ks[i] = (v->ks[i] + v->ks[j]) * 0.5f * 0.998f;
        v->ks_pos = j;
        s = out * 1.2f;
        break;
    }
    case INS_ORGAN:
        v->ph = wrap(v->ph + v->f / FS);
        s = fsin(v->ph) * 0.6f + fsin(wrap(v->ph * 2)) * 0.35f + fsin(wrap(v->ph * 3)) * 0.2f + fsin(wrap(v->ph * 4)) * 0.12f;
        break;
    case INS_STRINGS:
    {
        float vib = 1 + fsin(wrap(v->t * 5.5f / FS)) * 0.004f;
        v->ph = wrap(v->ph + v->f * vib / FS);
        v->ph2 = wrap(v->ph2 + v->f * 1.007f / FS);
        v->ph3 = wrap(v->ph3 + v->f * 0.994f / FS);
        float saw = (v->ph + v->ph2 + v->ph3) * (2.0f / 3) - 1;
        v->lp += (saw - v->lp) * 0.12f;
        v->lp2 += (v->lp - v->lp2) * 0.25f;
        s = v->lp2 * 1.2f;
        break;
    }
    case INS_FLUTE:
    {
        float vib = 1 + fsin(wrap(v->t * 5.0f / FS)) * 0.006f * (v->t > 4000);
        v->ph = wrap(v->ph + v->f * vib / FS);
        float breath = rnd_noise(v);
        v->lp += (breath - v->lp) * 0.2f;
        s = fsin(v->ph) * 0.9f + fsin(wrap(v->ph * 2)) * 0.1f + v->lp * 0.12f;
        break;
    }
    case INS_MARIMBA:
        v->ph = wrap(v->ph + v->f / FS);
        v->ph2 = wrap(v->ph2 + v->f * 4.0f / FS);
        s = fsin(v->ph) + fsin(v->ph2) * 0.3f * (v->t < 1500 ? 1.0f - v->t / 1500.0f : 0);
        break;
    case INS_OOH: case INS_AAH: case INS_EEH: case INS_ROBOT:
    {
        float vib = v->ins == INS_ROBOT ? 1.0f : 1 + fsin(wrap(v->t * 5.2f / FS)) * 0.008f;
        v->ph = wrap(v->ph + v->f * vib / FS);
        float src = v->ins == INS_ROBOT ? square(v->ph, 0.3f) * 0.6f : (v->ph * 2 - 1) + rnd_noise(v) * 0.05f;
        s = formants(v, src);
        if (v->ins == INS_ROBOT) s *= 0.6f + 0.4f * square(wrap(v->t * 18.0f / FS), 0.5f);   // "ro-bo-tic" wobble
        break;
    }
    case INS_C_TRI:
        v->ph = wrap(v->ph + v->f / FS);
        s = (v->ph < 0.5f ? v->ph * 4 - 1 : 3 - v->ph * 4);
        s = (int)(s * 8) / 8.0f;   // 8-bit steps
        break;
    case INS_C_PULSE:
        v->ph = wrap(v->ph + v->f / FS);
        s = square(v->ph, 0.25f);
        break;
    case INS_C_SQUARE:
        v->ph = wrap(v->ph + v->f / FS);
        s = square(v->ph, 0.5f);
        break;
    case INS_C_ARP:
    {
        static const float ratio[3] = {1.0f, 1.2599f, 1.4983f};   // a major chord, played very fast
        int k = (v->t / (SYN_FS / 22)) % 3;
        v->ph = wrap(v->ph + v->f * ratio[k] / FS);
        s = square(v->ph, 0.5f);
        break;
    }
    }

    // loudness envelope
    if (v->stage == 0) { v->env += v->atk; if (v->env >= 1) { v->env = 1; v->stage = 1; } }
    else if (v->stage == 1) v->env = v->sus + (v->env - v->sus) * v->dk;
    else v->env *= v->rk;
    if (v->gate > 0 && --v->gate == 0) sv_release(v);
    float a = (v->stage == 0 || v->t >= 30 || syn_is_drum(v->ins)) ? 1.0f : v->t / 30.0f;   // no clicks
    v->t++;
    if ((v->stage == 2 || v->sus == 0) && v->env < 0.0005f) v->on = false;
    return s * v->env * a * v->gain;
}

static void put16(uint8_t *p, uint16_t x) { p[0] = x; p[1] = x >> 8; }
static void put32(uint8_t *p, uint32_t x) { p[0] = x; p[1] = x >> 8; p[2] = x >> 16; p[3] = x >> 24; }

void wav_begin(FILE *f)
{
    uint8_t h[44] = {0};
    fwrite(h, 1, 44, f);
}

void wav_end(FILE *f, uint32_t frames)
{
    uint8_t h[44];
    uint32_t data = frames * 4;
    memcpy(h, "RIFF", 4); put32(h + 4, 36 + data); memcpy(h + 8, "WAVEfmt ", 8);
    put32(h + 16, 16); put16(h + 20, 1); put16(h + 22, 2); put32(h + 24, SYN_FS);
    put32(h + 28, SYN_FS * 4); put16(h + 32, 4); put16(h + 34, 16);
    memcpy(h + 36, "data", 4); put32(h + 40, data);
    fseek(f, 0, SEEK_SET);
    fwrite(h, 1, 44, f);
}
