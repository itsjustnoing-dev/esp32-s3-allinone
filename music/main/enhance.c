// Sound enhancer for a small speaker. A little speaker can't play deep bass and is quiet, so:
//   1. mono: mix left + right (with one speaker you'd lose whatever is only on the other side)
//   2. low cut: remove the deep bass the speaker can't play anyway (it only wastes loudness)
//   3. warmth: boost the low-mid range the speaker CAN play, so it sounds fuller
//   4. presence + air: a bit more clarity for voices and cymbals
//   5. a limiter: makes it loud without crackling (soft "squeeze" instead of hard clipping)
// Also measures 8 frequency bands for the visualizer.
#include "enhance.h"
#include <math.h>
#include <string.h>

typedef struct { float b0, b1, b2, a1, a2; float z1[2], z2[2]; } biquad_t;

static biquad_t hp, warm, presence, air;
static biquad_t band[EQ_BANDS];
static float band_env[EQ_BANDS];
static volatile float band_out[EQ_BANDS];
static int preset = EQ_SPEAKER, rate = 44100;
static bool mono = true;
static float env = 0, gain_now = 1;
static float pre_gain = 1, makeup = 1;
static volatile float meter;

static const char *const names[EQ_PRESETS] = {"Off (original)", "Speaker boost", "Big bass", "Voices", "Party (loud)"};
const char *eq_preset_name(int p) { return names[p >= 0 && p < EQ_PRESETS ? p : 0]; }

// filters from the "Audio EQ Cookbook" (Robert Bristow-Johnson)
static void set_peak(biquad_t *f, float fc, float q, float db)
{
    float A = powf(10, db / 40), w = 2 * (float)M_PI * fc / rate, al = sinf(w) / (2 * q), c = cosf(w);
    float a0 = 1 + al / A;
    f->b0 = (1 + al * A) / a0; f->b1 = -2 * c / a0; f->b2 = (1 - al * A) / a0;
    f->a1 = -2 * c / a0; f->a2 = (1 - al / A) / a0;
}
static void set_highshelf(biquad_t *f, float fc, float db)
{
    float A = powf(10, db / 40), w = 2 * (float)M_PI * fc / rate, c = cosf(w), s = sinf(w);
    float al = s / 2 * sqrtf(2), sa = 2 * sqrtf(A) * al;
    float a0 = (A + 1) - (A - 1) * c + sa;
    f->b0 = A * ((A + 1) + (A - 1) * c + sa) / a0;
    f->b1 = -2 * A * ((A - 1) + (A + 1) * c) / a0;
    f->b2 = A * ((A + 1) + (A - 1) * c - sa) / a0;
    f->a1 = 2 * ((A - 1) - (A + 1) * c) / a0;
    f->a2 = ((A + 1) - (A - 1) * c - sa) / a0;
}
static void set_highpass(biquad_t *f, float fc, float q)
{
    float w = 2 * (float)M_PI * fc / rate, c = cosf(w), al = sinf(w) / (2 * q), a0 = 1 + al;
    f->b0 = (1 + c) / 2 / a0; f->b1 = -(1 + c) / a0; f->b2 = (1 + c) / 2 / a0;
    f->a1 = -2 * c / a0; f->a2 = (1 - al) / a0;
}
static void set_bandpass(biquad_t *f, float fc, float q, float fs)
{
    float w = 2 * (float)M_PI * fc / fs, c = cosf(w), al = sinf(w) / (2 * q), a0 = 1 + al;
    f->b0 = al / a0; f->b1 = 0; f->b2 = -al / a0;
    f->a1 = -2 * c / a0; f->a2 = (1 - al) / a0;
}
static void set_flat(biquad_t *f) { f->b0 = 1; f->b1 = f->b2 = f->a1 = f->a2 = 0; }

static inline float run(biquad_t *f, int ch, float x)
{
    float y = f->b0 * x + f->z1[ch];
    f->z1[ch] = f->b1 * x - f->a1 * y + f->z2[ch];
    f->z2[ch] = f->b2 * x - f->a2 * y;
    return y;
}

static void setup(void)
{
    // which filters for which preset: low cut (Hz), warmth (Hz, dB), presence (dB), air (dB), loudness
    float hp_f = 0, warm_f = 250, warm_db = 0, pres_db = 0, air_db = 0;
    pre_gain = 1; makeup = 1;
    switch (preset)
    {
    case EQ_SPEAKER: hp_f = 110; warm_f = 260; warm_db = 5; pres_db = 2; air_db = 3; pre_gain = 1.6f; break;
    case EQ_BASS: hp_f = 80; warm_f = 170; warm_db = 8; pres_db = 0; air_db = 1; pre_gain = 1.4f; break;
    case EQ_VOICE: hp_f = 160; warm_f = 300; warm_db = 2; pres_db = 5; air_db = 1; pre_gain = 1.6f; break;
    case EQ_PARTY: hp_f = 120; warm_f = 220; warm_db = 6; pres_db = 3; air_db = 4; pre_gain = 2.6f; break;
    default: break;
    }
    if (hp_f > 0) set_highpass(&hp, hp_f, 0.707f); else set_flat(&hp);
    if (warm_db) set_peak(&warm, warm_f, 0.9f, warm_db); else set_flat(&warm);
    if (pres_db) set_peak(&presence, 2800, 1.0f, pres_db); else set_flat(&presence);
    if (air_db) set_highshelf(&air, 7000, air_db); else set_flat(&air);
    // the analyzer looks at every 4th sample only (cheaper), so its "sample rate" is rate / 4
    static const float fc[EQ_BANDS] = {60, 120, 250, 500, 1000, 1800, 3000, 4500};
    float fs = rate / 4.0f;
    for (int i = 0; i < EQ_BANDS; i++) set_bandpass(&band[i], fc[i] < fs * 0.45f ? fc[i] : fs * 0.42f, 1.4f, fs);
    biquad_t *all[4] = {&hp, &warm, &presence, &air};
    for (int i = 0; i < 4; i++) memset(all[i]->z1, 0, sizeof(all[i]->z1) * 2);
}

void eq_set_preset(int p) { preset = p >= 0 && p < EQ_PRESETS ? p : EQ_SPEAKER; setup(); }
int eq_get_preset(void) { return preset; }
void eq_set_mono(bool on) { mono = on; }
bool eq_get_mono(void) { return mono; }
void eq_set_rate(int r) { if (r > 0 && r != rate) { rate = r; setup(); } }

void eq_bands(float *out)
{
    for (int i = 0; i < EQ_BANDS; i++) out[i] = band_out[i];
}

void eq_process(int16_t *buf, int frames, float volume)
{
    if (!frames) return;
    bool on = preset != EQ_OFF;
    float g = volume * (on ? pre_gain : 1);
    // limiter: quick to squeeze loud parts, slow to let go, so it doesn't "pump"
    const float att = 0.02f, rel = 0.0004f, ceiling = 0.92f;
    for (int i = 0; i < frames; i++)
    {
        float l = buf[2 * i] / 32768.0f, r = buf[2 * i + 1] / 32768.0f;
        if (mono) { l = r = (l + r) * 0.5f; }
        // the visualizer listens before the sound gets changed
        if ((i & 3) == 0)
        {
            float m = (l + r) * 0.5f;
            for (int b = 0; b < EQ_BANDS; b++)
            {
                float y = run(&band[b], 0, m);
                y = y < 0 ? -y : y;
                band_env[b] += (y - band_env[b]) * (y > band_env[b] ? 0.25f : 0.004f);
            }
        }
        if (on)
        {
            l = run(&air, 0, run(&presence, 0, run(&warm, 0, run(&hp, 0, l))));
            r = mono ? l : run(&air, 1, run(&presence, 1, run(&warm, 1, run(&hp, 1, r))));
        }
        l *= g; r *= g;
        float pk = fabsf(l) > fabsf(r) ? fabsf(l) : fabsf(r);
        env += (pk - env) * (pk > env ? att : rel);
        float want = env > ceiling ? ceiling / env : 1;
        gain_now += (want - gain_now) * (want < gain_now ? 0.05f : 0.002f);
        l *= gain_now * makeup; r *= gain_now * makeup;
        // soft clip what's left over (gentle, no harsh crackle)
        if (l > 0.95f) l = 0.95f + (l - 0.95f) / (1 + (l - 0.95f) * 20); else if (l < -0.95f) l = -0.95f + (l + 0.95f) / (1 - (l + 0.95f) * 20);
        if (r > 0.95f) r = 0.95f + (r - 0.95f) / (1 + (r - 0.95f) * 20); else if (r < -0.95f) r = -0.95f + (r + 0.95f) / (1 - (r + 0.95f) * 20);
        int il = (int)(l * 32767), ir = (int)(r * 32767);
        buf[2 * i] = il > 32767 ? 32767 : il < -32768 ? -32768 : il;
        buf[2 * i + 1] = ir > 32767 ? 32767 : ir < -32768 ? -32768 : ir;
    }
    for (int b = 0; b < EQ_BANDS; b++)
    {
        float v = band_env[b] * (3.0f + b * 0.9f);   // high bands are naturally weaker
        band_out[b] = v > 1 ? 1 : v;
    }
    meter = env;
}
