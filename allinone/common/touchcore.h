// The careful way to read the XPT2046 touch chip, shared by every program's touch.c (Boot Manager, Games, Media Player).
//
// Why taps used to land a bit off:
//  - one quick reading per point, with the chip switching on and off between readings (noisy),
//  - the tap took the LAST reading before the finger lifted, and while a finger lifts the pressure drops
//    and the point slides away.
// Now: the chip stays on while it measures, the first reading after switching is thrown away, 9 readings per
// direction are sorted and the middle 5 averaged, and a tap uses the middle of its readings without the last two.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <math.h>

#include "syscfg.h"

typedef int (*tc_read_fn)(uint8_t cmd);

// The setup is saved for the screen as it was made; SYS_FLIP turns the picture half around, and the taps with it.
// (its own inverse: the setup screen uses it too)
static inline void tc_flip(int *x, int *y) { if (sys_on(SYS_FLIP)) { *x = 319 - *x; *y = 239 - *y; } }


static int tc_cmp(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }

// one steady point in raw chip numbers (0..4095). false = no touch (or too shaky to trust)
static inline bool tc_sample(tc_read_fn rd, int *rx, int *ry)
{
    // pressure: a real touch gives a middle value. A missing chip or a broken wire gives 0 or 4095.
    int z1 = rd(0xB1), z2 = rd(0xC1);
    if (z1 < 90 || z1 > 4000 || z2 < z1) { rd(0x90); return false; }
    int xs[9], ys[9];
    rd(0xD1);                                   // the first reading after switching direction settles: thrown away
    for (int i = 0; i < 9; i++) xs[i] = rd(0xD1);
    rd(0x91);
    for (int i = 0; i < 9; i++) ys[i] = rd(0x91);
    int z1b = rd(0xB1);                         // still pressed? (lifting the finger gives wild values)
    rd(0x90);                                   // power down again
    if (z1b < 90 || z1b > 4000) return false;
    qsort(xs, 9, sizeof(int), tc_cmp);
    qsort(ys, 9, sizeof(int), tc_cmp);
    if (xs[6] - xs[2] > 90 || ys[6] - ys[2] > 90) return false;   // shaky: wait for a better one
    int sx = 0, sy = 0;
    for (int i = 2; i <= 6; i++) { sx += xs[i]; sy += ys[i]; }
    sx = (sx + 2) / 5;
    sy = (sy + 2) / 5;
    if (sx < 30 || sx > 4070 || sy < 30 || sy > 4070) return false;
    *rx = sx;
    *ry = sy;
    return true;
}

// turns a stream of "pressed at x, y" / "not pressed" into taps
#define TC_KEEP 16
typedef struct {
    bool down;
    int n;                       // readings in this press
    int xs[TC_KEEP], ys[TC_KEEP];  // the last TC_KEEP of them (a ring)
} tc_tap_t;

static int tc_median(int *v, int n)
{
    int t[TC_KEEP];
    for (int i = 0; i < n; i++) t[i] = v[i];
    qsort(t, n, sizeof(int), tc_cmp);
    return n & 1 ? t[n / 2] : (t[n / 2 - 1] + t[n / 2] + 1) / 2;
}

// call every poll. true once when a tap ends: *x, *y = where it was
static inline bool tc_tap_feed(tc_tap_t *t, bool pressed, int x, int y, int *ox, int *oy)
{
    if (pressed)
    {
        if (!t->down) { t->down = true; t->n = 0; }
        t->xs[t->n % TC_KEEP] = x;
        t->ys[t->n % TC_KEEP] = y;
        t->n++;
        return false;
    }
    if (!t->down) return false;
    t->down = false;
    if (t->n < 2) return false;                 // one reading = a bump, not a tap
    // the readings in time order, without the last two (the finger lifting) when there are enough
    int n = t->n < TC_KEEP ? t->n : TC_KEEP, first = t->n - n;
    int use = n >= 5 ? n - 2 : n;
    int vx[TC_KEEP], vy[TC_KEEP];
    for (int i = 0; i < use; i++) { vx[i] = t->xs[(first + i) % TC_KEEP]; vy[i] = t->ys[(first + i) % TC_KEEP]; }
    *ox = tc_median(vx, use);
    *oy = tc_median(vy, use);
    return true;
}

// 5-point (or more) touch setup: the best fit of screen = a*rx + b*ry + c (least squares).
// false = the points don't make sense (all in one spot or on one line: the wires are wrong)
static inline bool tc_fit(const int *rx, const int *ry, const int *s, int n, float *a, float *b, float *c)
{
    double sxx = 0, sxy = 0, sx = 0, syy = 0, sy = 0, sxs = 0, sys = 0, ss = 0;
    for (int i = 0; i < n; i++)
    {
        double x = rx[i], y = ry[i];
        sxx += x * x; sxy += x * y; sx += x; syy += y * y; sy += y;
        sxs += x * s[i]; sys += y * s[i]; ss += s[i];
    }
    // normal equations: [sxx sxy sx; sxy syy sy; sx sy n] * [a b c] = [sxs sys ss]
    double m[3][4] = {{sxx, sxy, sx, sxs}, {sxy, syy, sy, sys}, {sx, sy, (double)n, ss}};
    for (int col = 0; col < 3; col++)
    {
        int p = col;
        for (int r = col + 1; r < 3; r++) if (fabs(m[r][col]) > fabs(m[p][col])) p = r;
        if (fabs(m[p][col]) < 1e-9) return false;
        if (p != col) for (int k = 0; k < 4; k++) { double t = m[p][k]; m[p][k] = m[col][k]; m[col][k] = t; }
        for (int r = 0; r < 3; r++)
        {
            if (r == col) continue;
            double f = m[r][col] / m[col][col];
            for (int k = col; k < 4; k++) m[r][k] -= f * m[col][k];
        }
    }
    *a = (float)(m[0][3] / m[0][0]);
    *b = (float)(m[1][3] / m[1][1]);
    *c = (float)(m[2][3] / m[2][2]);
    return true;
}
