// Playback speed without changing how high the sound is (WSOLA: "waveform similarity overlap-add").
// The sound is cut into small overlapping pieces (23 ms). For slow speed the pieces are taken closer together
// (so some sound is used twice), for fast speed further apart (some sound is skipped). Each piece is shifted
// a little so its wave lines up with the one before (no echo / clicks), then they are blended together.
#include "stretch.h"
#include <string.h>
#include <math.h>
#include "esp_heap_caps.h"

#define N 1024           // piece length (frames)
#define HS (N / 2)       // output step
#define TOL 200          // how far a piece may shift to line up
#define IN_MAX 16384     // frames of decoded sound kept

static int16_t *in;      // stereo
static long in_base, in_len;   // in[0] is frame number in_base of the song (since the last reset)
static double ana;       // where the next piece should come from (frame number)
static long prev_cont = -1;
static float ola[HS * 2];
static float win[N];
static int16_t pend[HS * 2];
static int pend_n, pend_pos;
static float speed = 1.0f;
static bool src_end;
static long consumed_mark;

void stretch_set_speed(float s) { speed = s < 0.1f ? 0.1f : s > 4 ? 4 : s; }
float stretch_speed(void) { return speed; }

// frames already read from the song but not played yet (they count as "played" when leaving the stretcher)
int stretch_unused(void)
{
    long u = in_base + in_len - (long)ana;
    return in && u > 0 ? (int)u : 0;
}

void stretch_reset(void)
{
    if (!in)
    {
        in = heap_caps_malloc(IN_MAX * 4, MALLOC_CAP_SPIRAM);
        for (int i = 0; i < N; i++) win[i] = 0.5f - 0.5f * cosf(2 * (float)M_PI * i / N);
    }
    in_base = in_len = 0;
    ana = 0;
    prev_cont = -1;
    memset(ola, 0, sizeof(ola));
    pend_n = pend_pos = 0;
    src_end = false;
    consumed_mark = 0;
}

// have frames up to (not including) 'upto' in the buffer; false = the song ended before that
static bool ensure(long upto, int (*read_fn)(int16_t *, int))
{
    while (in_base + in_len < upto)
    {
        if (src_end) return false;
        // drop what's no longer needed
        long keep = (long)ana - TOL - 8;
        if (prev_cont >= 0 && prev_cont < keep) keep = prev_cont;
        if (keep > in_base && keep - in_base > IN_MAX / 2)
        {
            long drop = keep - in_base;
            memmove(in, in + drop * 2, (in_len - drop) * 4);
            in_base += drop;
            in_len -= drop;
        }
        int room = IN_MAX - in_len;
        if (room <= 0) return false;
        int want = room > 2048 ? 2048 : room;
        int got = read_fn(in + in_len * 2, want);
        if (got <= 0) { src_end = true; return false; }
        in_len += got;
    }
    return true;
}

static inline float mono(long f) { const int16_t *p = in + (f - in_base) * 2; return (p[0] + p[1]) * 0.5f; }

// one piece -> HS frames into pend. false = no more sound
static bool hop(int (*read_fn)(int16_t *, int))
{
    long nominal = (long)ana;
    long lo = nominal - TOL < in_base ? in_base : nominal - TOL;
    if (!ensure(nominal + TOL + N, read_fn))
    {
        // the end of the song: whatever is left
        if (in_base + in_len < nominal + N) return false;
    }
    long seg = nominal;
    if (prev_cont >= 0 && prev_cont + HS <= in_base + in_len)
    {
        // line the piece up with the natural continuation of the last one
        float best = -1e30f;
        for (long s = lo; s <= nominal + TOL && s + N <= in_base + in_len; s += 4)
        {
            float c = 0;
            for (int k = 0; k < HS; k += 8) c += mono(s + k) * mono(prev_cont + k);
            if (c > best) { best = c; seg = s; }
        }
    }
    if (seg + N > in_base + in_len) return false;
    const int16_t *x = in + (seg - in_base) * 2;
    for (int k = 0; k < HS; k++)
        for (int ch = 0; ch < 2; ch++)
        {
            float v = ola[k * 2 + ch] + x[k * 2 + ch] * win[k];
            ola[k * 2 + ch] = x[(k + HS) * 2 + ch] * win[k + HS];
            pend[k * 2 + ch] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
        }
    pend_n = HS;
    pend_pos = 0;
    prev_cont = seg + HS;
    ana += HS * speed;
    return true;
}

int stretch_process(int16_t *out, int n, int (*read_fn)(int16_t *, int), int *consumed)
{
    if (!in) stretch_reset();
    int done = 0;
    while (done < n)
    {
        if (pend_pos >= pend_n && !hop(read_fn)) break;
        int k = pend_n - pend_pos;
        if (k > n - done) k = n - done;
        memcpy(out + done * 2, pend + pend_pos * 2, k * 4);
        pend_pos += k;
        done += k;
    }
    // how far the song moved on (for the time bar and the video)
    long now = (long)ana;
    *consumed = (int)(now - consumed_mark);
    consumed_mark = now;
    return done;
}
