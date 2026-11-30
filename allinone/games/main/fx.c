// Sound effects mixer: up to 10 short sounds + 4 humming tones, mixed into the speaker stream.
#include "fx.h"
#include "sfx.h"
#include "synth.h"
#include <math.h>
#include <string.h>

typedef struct { uint8_t wave, env; float f0, f1, dur, vol, nk; } fxdef_t;
// wave: 0 sine, 1 square, 2 noise, 3 noise + sine.   env: 0 fade out, 1 swell up and down
static const fxdef_t defs[FX_COUNT] = {
    [FX_DIG]    = {2, 0, 0, 0, 0.07f, 0.5f, 0.25f},
    [FX_BREAK]  = {3, 0, 180, 60, 0.22f, 0.8f, 0.15f},
    [FX_PLACE]  = {3, 0, 160, 90, 0.09f, 0.7f, 0.3f},
    [FX_JUMP]   = {1, 0, 300, 620, 0.12f, 0.22f, 0},
    [FX_STEP]   = {2, 0, 0, 0, 0.04f, 0.3f, 0.1f},
    [FX_POP]    = {0, 0, 600, 1400, 0.06f, 0.45f, 0},
    [FX_BOOM]   = {3, 0, 60, 28, 0.8f, 1.5f, 0.05f},
    [FX_SPLAT]  = {3, 0, 300, 70, 0.25f, 0.9f, 0.3f},
    [FX_THUD]   = {3, 0, 120, 50, 0.12f, 0.9f, 0.1f},
    [FX_SWOOSH] = {2, 1, 0, 0, 0.2f, 0.6f, 0.2f},
    [FX_ZAP]    = {1, 0, 1500, 200, 0.15f, 0.28f, 0},
    [FX_CLICK]  = {1, 0, 2000, 2000, 0.015f, 0.3f, 0},
    [FX_MATCH]  = {0, 0, 880, 1320, 0.13f, 0.38f, 0},
    [FX_DING]   = {0, 0, 1320, 1320, 0.4f, 0.32f, 0},
    [FX_BAD]    = {1, 0, 220, 150, 0.2f, 0.28f, 0},
    [FX_SPARK]  = {2, 0, 0, 0, 0.1f, 0.45f, 0.85f},
    [FX_SIZZLE] = {2, 1, 0, 0, 0.6f, 0.3f, 0.75f},
    [FX_SPLASH] = {2, 1, 0, 0, 0.35f, 0.6f, 0.35f},
};

typedef struct { bool on; uint8_t type; float t, dur, ph, lp, vol, pitch; uint32_t rng; } fvoice_t;
#define NV 10
static fvoice_t vo[NV];
typedef struct { float freq, vol, cur, ph; int wave; } hum_t;
static hum_t hums[4];

#define Q 16
static volatile uint8_t q_type[Q];
static volatile float q_vol[Q], q_pitch[Q];
static volatile int q_head, q_tail;

void fx_playv(int type, float vol, float pitch)
{
    if (type < 0 || type >= FX_COUNT) return;
    int h = q_head, n = (h + 1) % Q;
    if (n == q_tail) return;
    q_type[h] = type; q_vol[h] = vol; q_pitch[h] = pitch;
    __sync_synchronize();
    q_head = n;
}
void fx_play(int type) { fx_playv(type, 1, 1); }

void fx_hum(int id, float freq, float vol, int wave)
{
    if (id < 0 || id > 3) return;
    hums[id].freq = freq;
    hums[id].vol = vol;
    hums[id].wave = wave;
}

static inline float fs(float ph) { ph -= (int)ph; float x = ph * 2 - 1; return 4 * x * (1 - fabsf(x)); }

static void start_voice(int type, float vol, float pitch)
{
    int best = 0;
    float most = -1;
    for (int i = 0; i < NV; i++)
    {
        if (!vo[i].on) { best = i; break; }
        float p = vo[i].t / vo[i].dur;
        if (p > most) { most = p; best = i; }
    }
    vo[best] = (fvoice_t){true, (uint8_t)type, 0, defs[type].dur, 0, 0, vol, pitch, 0x12345u + best * 977u + type * 131u + vo[best].rng};
}

static void render(int16_t *buf, int frames)
{
    while (q_tail != q_head)
    {
        int i = q_tail;
        start_voice(q_type[i], q_vol[i], q_pitch[i]);
        q_tail = (i + 1) % Q;
    }
    bool on = sfx_enabled();
    const float FS = SFX_RATE;
    for (int i = 0; i < frames; i++)
    {
        float m = 0;
        for (int k = 0; k < NV; k++)
        {
            fvoice_t *v = &vo[k];
            if (!v->on) continue;
            const fxdef_t *d = &defs[v->type];
            float p = v->t / v->dur, q = 1 - p;
            float env = d->env ? sinf(3.14159f * p) : q * q;
            float s = 0;
            float f = (d->f0 + (d->f1 - d->f0) * p) * v->pitch;
            if (d->wave == 0 || d->wave == 1 || d->wave == 3)
            {
                v->ph += f / FS;
                float w = fs(v->ph);
                if (d->wave == 1) w = w > 0 ? 0.6f : -0.6f;
                s += w * (d->wave == 3 ? 0.8f : 1.0f);
            }
            if (d->wave >= 2)
            {
                v->rng ^= v->rng << 13; v->rng ^= v->rng >> 17; v->rng ^= v->rng << 5;
                float n = (int32_t)v->rng * (1.0f / 2147483648.0f);
                v->lp += d->nk * (n - v->lp);
                s += v->lp * (d->nk > 0.6f ? 1.0f : 2.0f);
            }
            m += s * env * d->vol * v->vol;
            v->t += 1.0f / FS;
            if (v->t >= v->dur) v->on = false;
        }
        for (int k = 0; k < 4; k++)
        {
            hum_t *h = &hums[k];
            h->cur += (h->vol - h->cur) * 0.002f;
            if (h->cur < 0.0005f) continue;
            h->ph += h->freq / FS;
            float w = fs(h->ph);
            if (h->wave == 1) w = w > 0 ? 0.5f : -0.5f;
            else if (h->wave == 2) { float x = h->ph - (int)h->ph; w = (x * 2 - 1) * 0.6f; }
            m += w * h->cur;
        }
        int16_t o = on ? syn_out(m * 0.8f) : 0;
        buf[i * 2] = buf[i * 2 + 1] = o;
    }
}

void fx_start(void)
{
    memset(vo, 0, sizeof(vo));
    memset(hums, 0, sizeof(hums));
    q_head = q_tail = 0;
    sfx_set_render(render);
}

void fx_stop(void)
{
    sfx_set_render(NULL);
    memset(hums, 0, sizeof(hums));
}
