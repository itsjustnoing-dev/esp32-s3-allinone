// Circuit Lab: build circuits on a board and watch them work. A real little circuit simulator
// (nodal analysis) works out every voltage and current: LEDs light up, motors spin, buzzers buzz,
// LEDs without a resistor burn out, and a short circuit makes the battery hot.
//
//   Stick: move     A / click: place the part (or use it: flip a switch, press a button, change a value)
//   SELECT: next part   GPIO3: turn the part   B: remove the part   START: menu
//   Touch: tap a square to place / use, tap the bottom bar to choose a part
// Wires join up by themselves with the wires and parts next to them.
#include "games.h"
#include "fx.h"
#include "ui.h"
#include "touch.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <sys/stat.h>

#define W SCREEN_W
#define H SCREEN_H
#define NC 13
#define NR 8
#define CS 24
#define OX 4
#define OY 26
#define NNODE ((NC + 1) * NR + NC * (NR + 1))
#define SAVE_DIR SD_MOUNT "/circuits"
#define SAVE_FILE SAVE_DIR "/circuit1.dat"

enum { P_NONE, P_WIRE, P_BAT9, P_BAT3, P_RES, P_LED, P_LAMP, P_SWITCH, P_BUTTON, P_BUZZER, P_MOTOR, P_KNOB, P_AMP, P_VOLT, NPART };
static const char *pname[NPART] = {"", "Wire", "Battery 9V", "Battery 3V", "Resistor", "LED", "Lamp", "Switch", "Push button",
                                   "Buzzer", "Motor", "Knob (variable resistor)", "Ammeter (current)", "Voltmeter"};
static const char *pabout[NPART] = {"", "joins things together", "9 volts, + side marked", "3 volts", "click: change the value",
                                    "click: colour. Needs a resistor!", "a little light bulb", "click: on / off", "hold A to press it",
                                    "beeps when current flows", "spins with current", "click: turn the knob", "shows the current",
                                    "shows the voltage across it"};
static const int res_vals[4] = {100, 220, 1000, 10000};
static const char *led_names[5] = {"red", "green", "blue", "yellow", "white"};
static const float led_vf[5] = {1.8f, 2.1f, 3.0f, 2.0f, 3.0f};
static const uint16_t led_col[5] = {HEX(0xFF3030), HEX(0x30FF50), HEX(0x3080FF), HEX(0xFFE030), HEX(0xF0F0FF)};

typedef struct { uint8_t type, rot, val; bool on, burnt; float i, v, ph; } cell_t;
static cell_t b[NR][NC];
static int cur_c = 6, cur_r = 4, sel = P_WIRE;
static bool dirty = true;
static float nodev[NNODE];
static int root_of[NNODE];
static float vmin, vmax, hot_t, msg_t;
static char msg[64];
static float *mat;
static bool short_now;

static cell_t mk(int type, int rot, int val, int on)
{
    cell_t e = {0};
    e.type = type; e.rot = rot; e.val = val; e.on = on;
    return e;
}

static int vnode(int c, int r) { return r * (NC + 1) + c; }
static int hnode(int c, int r) { return (NC + 1) * NR + r * NC + c; }

static void say(const char *s) { snprintf(msg, sizeof(msg), "%s", s); msg_t = 3; }

static bool is_part(int t) { return t > P_WIRE; }
static bool horiz(const cell_t *e) { return (e->rot & 1) == 0; }

// the two ends of a part: a = + side (anode), k = - side
static void ends(int c, int r, int *a, int *k)
{
    const cell_t *e = &b[r][c];
    int L = vnode(c, r), R = vnode(c + 1, r), T = hnode(c, r), B = hnode(c, r + 1);
    switch (e->rot & 3)
    {
    case 0: *a = R; *k = L; break;
    case 1: *a = B; *k = T; break;
    case 2: *a = L; *k = R; break;
    default: *a = T; *k = B; break;
    }
}

static const cell_t *cell_at(int c, int r)
{
    static const cell_t empty = {0};
    if (c < 0 || r < 0 || c >= NC || r >= NR) return &empty;
    return &b[r][c];
}

// does a wire at (c,r) join its side d? (0 left, 1 right, 2 up, 3 down)
static bool wire_joins(int c, int r, int d)
{
    static const int dc[4] = {-1, 1, 0, 0}, dr[4] = {0, 0, -1, 1};
    const cell_t *n = cell_at(c + dc[d], r + dr[d]);
    if (n->type == P_WIRE) return true;
    if (is_part(n->type)) return (d < 2) == horiz(n);
    return false;
}

static int uf[NNODE];
static int find(int x) { while (uf[x] != x) { uf[x] = uf[uf[x]]; x = uf[x]; } return x; }
static void join(int a, int c) { a = find(a); c = find(c); if (a != c) uf[a] = c; }

// ---------------------------------------------------------------- the simulator

static float part_g(const cell_t *e)
{
    switch (e->type)
    {
    case P_RES: return 1.0f / res_vals[e->val & 3];
    case P_LAMP: return 1.0f / 24;
    case P_SWITCH: return e->on ? 1000 : 0;
    case P_BUTTON: return e->on ? 1000 : 0;
    case P_BUZZER: return 1.0f / 220;
    case P_MOTOR: return 1.0f / 12;
    case P_KNOB: return 1.0f / (100 + 990.0f * (e->val % 11) * (e->val % 11));   // 100 ohm .. ~100k
    case P_AMP: return 1000;
    case P_VOLT: return 1e-7f;
    default: return 0;
    }
}

static int nidx[NNODE];

static void stamp_g(float *G, int n, int a, int k, float g)
{
    if (a >= 0) G[a * (n + 1) + a] += g;
    if (k >= 0) G[k * (n + 1) + k] += g;
    if (a >= 0 && k >= 0) { G[a * (n + 1) + k] -= g; G[k * (n + 1) + a] -= g; }
}
static void stamp_i(float *G, int n, int a, float i) { if (a >= 0) G[a * (n + 1) + n] += i; }   // current into node a

static bool solve_once(int n)
{
    float *G = mat;
    memset(G, 0, n * (n + 1) * sizeof(float));
    for (int i = 0; i < n; i++) G[i * (n + 1) + i] += 1e-7f;   // a tiny leak keeps the maths happy
    for (int r = 0; r < NR; r++)
        for (int c = 0; c < NC; c++)
        {
            cell_t *e = &b[r][c];
            if (!is_part(e->type)) continue;
            int a, k;
            ends(c, r, &a, &k);
            a = nidx[find(a)]; k = nidx[find(k)];
            if (e->type == P_BAT9 || e->type == P_BAT3)
            {
                float V = e->type == P_BAT9 ? 9 : 3, g = 1.0f;     // 1 ohm inside the battery
                stamp_g(G, n, a, k, g);
                stamp_i(G, n, a, V * g);
                stamp_i(G, n, k, -V * g);
            }
            else if (e->type == P_LED)
            {
                if (e->burnt) continue;
                if (e->on)
                {
                    float g = 1.0f / 15, vf = led_vf[e->val % 5];
                    stamp_g(G, n, a, k, g);
                    stamp_i(G, n, a, g * vf);
                    stamp_i(G, n, k, -g * vf);
                }
                else stamp_g(G, n, a, k, 1e-7f);
            }
            else
            {
                float g = part_g(e);
                if (g > 0) stamp_g(G, n, a, k, g);
            }
        }
    // Gaussian elimination
    for (int col = 0; col < n; col++)
    {
        int piv = col;
        float best = fabsf(G[col * (n + 1) + col]);
        for (int r = col + 1; r < n; r++) { float v = fabsf(G[r * (n + 1) + col]); if (v > best) { best = v; piv = r; } }
        if (best < 1e-12f) continue;
        if (piv != col)
            for (int j = col; j <= n; j++) { float t = G[col * (n + 1) + j]; G[col * (n + 1) + j] = G[piv * (n + 1) + j]; G[piv * (n + 1) + j] = t; }
        float d = G[col * (n + 1) + col];
        for (int r = col + 1; r < n; r++)
        {
            float f = G[r * (n + 1) + col] / d;
            if (f == 0) continue;
            float *rowr = &G[r * (n + 1)], *rowc = &G[col * (n + 1)];
            for (int j = col; j <= n; j++) rowr[j] -= f * rowc[j];
        }
    }
    static float x[NNODE];
    for (int r = n - 1; r >= 0; r--)
    {
        float s = G[r * (n + 1) + n];
        for (int j = r + 1; j < n; j++) s -= G[r * (n + 1) + j] * x[j];
        float d = G[r * (n + 1) + r];
        x[r] = fabsf(d) > 1e-12f ? s / d : 0;
    }
    for (int i = 0; i < NNODE; i++) nodev[i] = nidx[find(i)] >= 0 ? x[nidx[find(i)]] : 0;
    // LEDs: on or off? (true = changed, solve again)
    bool changed = false;
    for (int r = 0; r < NR; r++)
        for (int c = 0; c < NC; c++)
        {
            cell_t *e = &b[r][c];
            if (e->type != P_LED || e->burnt) continue;
            int a, k;
            ends(c, r, &a, &k);
            float vd = nodev[a] - nodev[k], vf = led_vf[e->val % 5];
            bool on = e->on ? (vd - vf) > -0.001f : vd > vf;
            if (on != e->on) { e->on = on; changed = true; }
        }
    return changed;
}

static void solve(void)
{
    for (int i = 0; i < NNODE; i++) uf[i] = i;
    for (int r = 0; r < NR; r++)
        for (int c = 0; c < NC; c++)
        {
            if (b[r][c].type != P_WIRE) continue;
            int sides[4] = {vnode(c, r), vnode(c + 1, r), hnode(c, r), hnode(c, r + 1)};
            int first = -1;
            for (int d = 0; d < 4; d++)
                if (wire_joins(c, r, d)) { if (first < 0) first = sides[d]; else join(first, sides[d]); }
        }
    // number the nodes that parts touch
    for (int i = 0; i < NNODE; i++) nidx[i] = -1;
    int n = 0;
    for (int r = 0; r < NR; r++)
        for (int c = 0; c < NC; c++)
        {
            if (!is_part(b[r][c].type)) continue;
            int a, k;
            ends(c, r, &a, &k);
            a = find(a); k = find(k);
            if (nidx[a] < 0) nidx[a] = n++;
            if (nidx[k] < 0) nidx[k] = n++;
        }
    for (int i = 0; i < NNODE; i++) root_of[i] = find(i);
    if (n == 0) { for (int i = 0; i < NNODE; i++) nodev[i] = 0; vmin = vmax = 0; return; }
    for (int it = 0; it < 10; it++) if (!solve_once(n)) break;
    // currents through every part
    short_now = false;
    for (int r = 0; r < NR; r++)
        for (int c = 0; c < NC; c++)
        {
            cell_t *e = &b[r][c];
            if (!is_part(e->type)) continue;
            int a, k;
            ends(c, r, &a, &k);
            float vd = nodev[a] - nodev[k];
            e->v = vd;
            if (e->type == P_BAT9 || e->type == P_BAT3) { e->i = (e->type == P_BAT9 ? 9 : 3) - vd; if (e->i > 2) short_now = true; }
            else if (e->type == P_LED) e->i = e->on && !e->burnt ? (vd - led_vf[e->val % 5]) / 15 : 0;
            else e->i = vd * part_g(e);
        }
    // burnt LEDs (too much current)
    bool burnt = false;
    for (int r = 0; r < NR; r++)
        for (int c = 0; c < NC; c++)
        {
            cell_t *e = &b[r][c];
            if (e->type == P_LED && !e->burnt && e->i > 0.06f) { e->burnt = true; e->on = false; burnt = true; }
        }
    if (burnt)
    {
        fx_play(FX_POP);
        fx_playv(FX_SIZZLE, 0.6f, 1);
        say("POP! The LED burned out. Put a resistor in!");
        solve();
        return;
    }
    vmin = 1e9; vmax = -1e9;
    for (int i = 0; i < NNODE; i++)
        if (nidx[root_of[i]] >= 0) { if (nodev[i] < vmin) vmin = nodev[i]; if (nodev[i] > vmax) vmax = nodev[i]; }
    if (short_now) { say("SHORT CIRCUIT! The battery is getting hot!"); fx_play(FX_ZAP); }
}

// ---------------------------------------------------------------- drawing

static uint16_t volt_col(float v)
{
    if (vmax - vmin < 0.05f) return HEX(0x8A96A8);
    float f = (v - vmin) / (vmax - vmin);
    int r = (int)(60 + 195 * f), g = (int)(110 + 60 * (1 - fabsf(f - 0.5f) * 2)), bl = (int)(230 * (1 - f) + 40);
    return RGB(r > 255 ? 255 : r, g > 255 ? 255 : g, bl > 255 ? 255 : bl);
}

static void line2(int x0, int y0, int x1, int y1, uint16_t c)
{
    if (x0 == x1) gfx_rect(x0 - 1, y0 < y1 ? y0 : y1, 3, abs(y1 - y0) + 1, c);
    else gfx_rect(x0 < x1 ? x0 : x1, y0 - 1, abs(x1 - x0) + 1, 3, c);
}

static void draw_part(int c, int r, const cell_t *e, int x, int y)
{
    int cx = x + CS / 2, cy = y + CS / 2;
    int a, k;
    if (e->type == P_WIRE)
    {
        uint16_t col = volt_col(nodev[root_of[vnode(c, r)]]);
        int sides[4] = {vnode(c, r), vnode(c + 1, r), hnode(c, r), hnode(c, r + 1)};
        int ex[4] = {x, x + CS, cx, cx}, ey[4] = {cy, cy, y, y + CS};
        int nj = 0;
        for (int d = 0; d < 4; d++)
            if (wire_joins(c, r, d)) { col = volt_col(nodev[sides[d]]); line2(cx, cy, ex[d], ey[d], col); nj++; }
        gfx_circle(cx, cy, nj ? 2 : 3, nj ? col : HEX(0x8A96A8));
        return;
    }
    ends(c, r, &a, &k);
    bool h = horiz(e);
    // leads
    uint16_t ca = volt_col(nodev[a]), ck = volt_col(nodev[k]);
    int ax, ay, kx, ky;    // where the + and - leads end
    switch (e->rot & 3)
    {
    case 0: ax = x + CS; ay = cy; kx = x; ky = cy; break;
    case 1: ax = cx; ay = y + CS; kx = cx; ky = y; break;
    case 2: ax = x; ay = cy; kx = x + CS; ky = cy; break;
    default: ax = cx; ay = y; kx = cx; ky = y + CS; break;
    }
    line2(cx, cy, ax, ay, ca);
    line2(cx, cy, kx, ky, ck);
    int bw = h ? 14 : 8, bh = h ? 8 : 14;
    switch (e->type)
    {
    case P_BAT9: case P_BAT3:
    {
        uint16_t body = e->type == P_BAT9 ? HEX(0x303844) : HEX(0x404850);
        if (hot_t > 0 && e->i > 2) body = (millis() / 120) % 2 ? HEX(0xC03020) : HEX(0x803020);
        gfx_round_rect(cx - (h ? 9 : 6), cy - (h ? 6 : 9), h ? 18 : 12, h ? 12 : 18, 3, body);
        int px2 = cx + (ax - cx) * 5 / 12, py2 = cy + (ay - cy) * 5 / 12;
        gfx_rect(px2 - 2, py2, 5, 1, C_RED); gfx_rect(px2, py2 - 2, 1, 5, C_RED);
        int mx = cx + (kx - cx) * 5 / 12, my = cy + (ky - cy) * 5 / 12;
        gfx_rect(mx - 2, my, 5, 1, C_WHITE);
        gfx_text_center(cx, cy - 6, e->type == P_BAT9 ? "9" : "3", F_BOLD_S, C_YELLOW);
    } break;
    case P_RES: case P_KNOB:
        gfx_round_rect(cx - bw / 2, cy - bh / 2, bw, bh, 3, e->type == P_RES ? HEX(0xD8C098) : HEX(0x6A7484));
        if (e->type == P_RES)
        {
            // colour bands like real resistors: 100 = brown black brown, 220 = red red brown, 1k = brown black red, 10k = brown black orange
            static const uint32_t bands[4][3] = {{0x8A4A20, 0x101010, 0x8A4A20}, {0xE02020, 0xE02020, 0x8A4A20}, {0x8A4A20, 0x101010, 0xE02020}, {0x8A4A20, 0x101010, 0xFF9020}};
            for (int i = 0; i < 3; i++)
            {
                uint16_t bc = HEX(bands[e->val & 3][i]);
                if (h) gfx_rect(cx - 5 + i * 4, cy - bh / 2, 2, bh, bc);
                else gfx_rect(cx - bw / 2, cy - 5 + i * 4, bw, 2, bc);
            }
        }
        else
        {
            gfx_circle(cx, cy, 5, HEX(0xC8D0DA));
            float ang = -2.4f + 4.8f * (e->val % 11) / 10.0f;
            gfx_rect(cx + (int)(sinf(ang) * 4), cy - (int)(cosf(ang) * 4), 2, 2, C_RED);
        }
        break;
    case P_LED:
    {
        uint16_t lc = led_col[e->val % 5];
        if (e->burnt) lc = HEX(0x303030);
        float br = e->burnt ? 0 : fminf(1, e->i / 0.02f);
        if (br > 0.05f) gfx_circle(cx, cy, 6 + (int)(6 * br), lc);
        int tx = (ax - cx) / 2, ty = (ay - cy) / 2;   // triangle points to the - side
        gfx_triangle(cx - tx + (h ? 0 : -5), cy - ty + (h ? -5 : 0), cx - tx + (h ? 0 : 5), cy - ty + (h ? 5 : 0), cx + tx / 3, cy + ty / 3, br > 0.05f ? C_WHITE : lc);
        if (h) gfx_rect(cx + tx / 3 - 1, cy - 5, 2, 10, C_WHITE); else gfx_rect(cx - 5, cy + ty / 3 - 1, 10, 2, C_WHITE);
        if (e->burnt) { gfx_rect(cx - 2, cy - 11, 2, 2, HEX(0x707070)); gfx_rect(cx + 1, cy - 14, 2, 2, HEX(0x909090)); }
    } break;
    case P_LAMP:
    {
        float p = e->i * e->i * 24;
        float br = fminf(1, p / 1.5f);
        if (br > 0.05f) gfx_circle(cx, cy, 7 + (int)(5 * br), RGB(255, 230, 120));
        gfx_circle(cx, cy, 7, br > 0.05f ? RGB(255, 250, (int)(120 + 120 * br)) : HEX(0xC8D0DA));
        gfx_rect(cx - 3, cy, 7, 1, HEX(0x705030));
    } break;
    case P_SWITCH:
        gfx_circle(cx - (h ? 6 : 0), cy - (h ? 0 : 6), 2, C_WHITE);
        gfx_circle(cx + (h ? 6 : 0), cy + (h ? 0 : 6), 2, C_WHITE);
        if (e->on) line2(cx - (h ? 6 : 0), cy - (h ? 0 : 6), cx + (h ? 6 : 0), cy + (h ? 0 : 6), C_GREEN);
        else if (h) { for (int i = 0; i < 10; i++) gfx_rect(cx - 6 + i, cy - i / 2, 2, 2, C_ORANGE); }
        else { for (int i = 0; i < 10; i++) gfx_rect(cx + i / 2, cy - 6 + i, 2, 2, C_ORANGE); }
        break;
    case P_BUTTON:
        gfx_round_rect(cx - 7, cy - 7, 14, 14, 3, HEX(0x404850));
        gfx_circle(cx, cy, e->on ? 4 : 5, e->on ? C_GREEN : C_RED);
        break;
    case P_BUZZER:
        gfx_circle(cx, cy, 7, HEX(0x202024));
        gfx_circle(cx, cy, 2, HEX(0x606068));
        if (fabsf(e->i) > 0.004f && (millis() / 100) % 2) { gfx_rect(cx + 8, cy - 4, 1, 8, C_YELLOW); gfx_rect(cx + 10, cy - 6, 1, 12, C_YELLOW); }
        break;
    case P_MOTOR:
    {
        gfx_circle(cx, cy, 8, HEX(0x8090A0));
        for (int i = 0; i < 3; i++)
        {
            float an = e->ph + i * 2.094f;
            int bx = cx + (int)(cosf(an) * 7), by = cy + (int)(sinf(an) * 7);
            gfx_circle(bx, by, 2, HEX(0x4AA0FF));
        }
        gfx_text_center(cx, cy - 6, "M", F_BOLD_S, C_WHITE);
    } break;
    case P_AMP: case P_VOLT:
        gfx_circle(cx, cy, 8, HEX(0xF0F0F0));
        gfx_text_center(cx, cy - 6, e->type == P_AMP ? "A" : "V", F_BOLD_S, HEX(0x202020));
        break;
    }
    // current dots moving through the part
    if (is_part(e->type) && fabsf(e->i) > 0.0005f && e->type != P_VOLT)
    {
        float f = e->ph - floorf(e->ph);
        int x0 = e->type == P_BAT9 || e->type == P_BAT3 ? kx : ax, y0 = e->type == P_BAT9 || e->type == P_BAT3 ? ky : ay;
        int x1 = e->type == P_BAT9 || e->type == P_BAT3 ? ax : kx, y1 = e->type == P_BAT9 || e->type == P_BAT3 ? ay : ky;
        if (e->i < 0) { int t = x0; x0 = x1; x1 = t; t = y0; y0 = y1; y1 = t; }
        for (int d = 0; d < 2; d++)
        {
            float q = fmodf(f + d * 0.5f, 1);
            gfx_rect(x0 + (int)((x1 - x0) * q) - 1, y0 + (int)((y1 - y0) * q) - 1, 3, 3, C_YELLOW);
        }
    }
}

static void fmt_i(char *s, int n, float i)
{
    float a = fabsf(i);
    if (a >= 1) snprintf(s, n, "%.2f A", a);
    else snprintf(s, n, "%.1f mA", a * 1000);
}

static void draw(void)
{
    gfx_clear(HEX(0x0E3A2A));     // a green circuit board
    for (int r = 0; r <= NR; r++)
        for (int c = 0; c <= NC; c++)
            gfx_rect(OX + c * CS - 1, OY + r * CS - 1, 2, 2, HEX(0x2A6A50));
    for (int r = 0; r < NR; r++)
        for (int c = 0; c < NC; c++)
            if (b[r][c].type) draw_part(c, r, &b[r][c], OX + c * CS, OY + r * CS);
    // meter readings
    for (int r = 0; r < NR; r++)
        for (int c = 0; c < NC; c++)
        {
            const cell_t *e = &b[r][c];
            if (e->type != P_AMP && e->type != P_VOLT) continue;
            char s[16];
            if (e->type == P_AMP) fmt_i(s, sizeof(s), e->i);
            else snprintf(s, sizeof(s), "%.2f V", fabsf(e->v));
            int x = OX + c * CS + CS / 2, y = OY + r * CS + CS - 2;
            int w = gfx_text_width(s, F_SMALL);
            gfx_rect(x - w / 2 - 2, y, w + 4, 13, HEX(0x101010));
            gfx_text(x - w / 2, y, s, F_SMALL, C_GREEN, 0);
        }
    // cursor
    gfx_frame(OX + cur_c * CS, OY + cur_r * CS, CS, CS, 1, (millis() / 300) % 2 ? C_WHITE : C_YELLOW);
    // top line: message, or what is under the cursor
    gfx_rect(0, 0, W, OY - 2, C_HEADER);
    char s[80];
    const cell_t *e = &b[cur_r][cur_c];
    if (msg_t > 0) gfx_text(6, 5, msg, F_BOLD_S, short_now ? C_RED : C_ORANGE, W - 12);
    else if (is_part(e->type))
    {
        char iv[16];
        fmt_i(iv, sizeof(iv), e->i);
        if (e->type == P_RES) snprintf(s, sizeof(s), "Resistor %d ohm:  %.2f V  %s", res_vals[e->val & 3], fabsf(e->v), iv);
        else if (e->type == P_LED) snprintf(s, sizeof(s), "LED %s: %s%s", led_names[e->val % 5], e->burnt ? "BURNT" : iv, e->burnt ? " (B removes it)" : "");
        else if (e->type == P_KNOB) snprintf(s, sizeof(s), "Knob %d ohm:  %s", (int)(1 / part_g(e)), iv);
        else snprintf(s, sizeof(s), "%s:  %.2f V  %s", pname[e->type], fabsf(e->v), iv);
        gfx_text(6, 5, s, F_SMALL, C_WHITE, W - 12);
    }
    else gfx_text(6, 5, "A: place   SELECT: part   GPIO3: turn   B: remove", F_SMALL, C_MUTED, W - 12);
    // bottom: the chosen part
    gfx_rect(0, H - 22, W, 22, HEX(0x101820));
    gfx_text(6, H - 19, "<", F_BOLD, C_DIM, 0);
    gfx_text(20, H - 19, pname[sel], F_BOLD_S, C_ACCENT, 0);
    gfx_text(26 + gfx_text_width(pname[sel], F_BOLD_S), H - 18, pabout[sel], F_SMALL, C_MUTED, W - 50 - gfx_text_width(pname[sel], F_BOLD_S));
    gfx_text(W - 14, H - 19, ">", F_BOLD, C_DIM, 0);
}

// ---------------------------------------------------------------- saving

static void save(void)
{
    if (!sd_mount()) return;
    mkdir(SAVE_DIR, 0775);
    FILE *f = fopen(SAVE_FILE, "wb");
    if (!f) return;
    fwrite("CL01", 1, 4, f);
    for (int r = 0; r < NR; r++)
        for (int c = 0; c < NC; c++) { uint8_t d[3] = {b[r][c].type, b[r][c].rot, b[r][c].val}; fwrite(d, 3, 1, f); }
    fclose(f);
}

static void load_demo(void)
{
    memset(b, 0, sizeof(b));
    // battery -> switch -> resistor -> LED -> back, plus a motor on another branch
    b[2][2] = mk(P_BAT9, 3, 0, 0);
    b[1][2] = mk(P_WIRE, 0, 0, 0); b[1][3] = mk(P_WIRE, 0, 0, 0);
    b[1][4] = mk(P_SWITCH, 0, 1, true);
    b[1][5] = mk(P_RES, 0, 2, 0);
    b[1][6] = mk(P_WIRE, 0, 0, 0);
    b[1][7] = mk(P_LED, 2, 0, 0);
    b[1][8] = mk(P_WIRE, 0, 0, 0); b[2][8] = mk(P_WIRE, 0, 0, 0); b[3][8] = mk(P_WIRE, 0, 0, 0);
    b[3][2] = mk(P_WIRE, 0, 0, 0); b[4][2] = mk(P_WIRE, 0, 0, 0);
    for (int c = 3; c < 8; c++) b[4][c] = mk(P_WIRE, 0, 0, 0);
    b[4][8] = mk(P_WIRE, 0, 0, 0);
    b[1][9] = mk(P_WIRE, 0, 0, 0); b[1][10] = mk(P_WIRE, 0, 0, 0);
    b[2][10] = mk(P_MOTOR, 1, 0, 0);
    b[3][10] = mk(P_BUTTON, 1, 0, 0);
    b[4][10] = mk(P_WIRE, 0, 0, 0); b[4][9] = mk(P_WIRE, 0, 0, 0);
}

static void load(void)
{
    FILE *f = sd_mount() ? fopen(SAVE_FILE, "rb") : NULL;
    char m[4];
    if (!f || fread(m, 1, 4, f) != 4 || memcmp(m, "CL01", 4)) { if (f) fclose(f); load_demo(); return; }
    memset(b, 0, sizeof(b));
    for (int r = 0; r < NR; r++)
        for (int c = 0; c < NC; c++)
        {
            uint8_t d[3];
            if (fread(d, 3, 1, f) != 1) break;
            b[r][c].type = d[0] < NPART ? d[0] : 0;
            b[r][c].rot = d[1] & 3;
            b[r][c].val = d[2];
            b[r][c].on = b[r][c].type == P_SWITCH ? d[2] & 1 : false;
        }
    fclose(f);
}

// ---------------------------------------------------------------- the game

static void use_or_place(int c, int r)
{
    cell_t *e = &b[r][c];
    if (e->type == P_NONE)
    {
        *e = mk((uint8_t)sel, 0, 0, 0);
        if (sel == P_RES) e->val = 1;
        if (sel == P_KNOB) e->val = 5;
        // turn it the way the wires next to it go
        if (is_part(sel) && (cell_at(c, r - 1)->type || cell_at(c, r + 1)->type) && !cell_at(c - 1, r)->type && !cell_at(c + 1, r)->type) e->rot = 1;
        fx_play(FX_PLACE);
    }
    else if (e->type == P_SWITCH) { e->on = !e->on; e->val = e->on; fx_play(FX_CLICK); }
    else if (e->type == P_RES) { e->val = (e->val + 1) % 4; fx_play(FX_CLICK); char s[40]; snprintf(s, sizeof(s), "Resistor: %d ohm", res_vals[e->val]); say(s); }
    else if (e->type == P_LED)
    {
        if (e->burnt) { e->burnt = false; say("New LED. Don't forget the resistor!"); }
        else e->val = (e->val + 1) % 5;
        fx_play(FX_CLICK);
    }
    else if (e->type == P_KNOB) { e->val = (e->val + 1) % 11; fx_play(FX_CLICK); }
    else if (e->type == P_BUTTON) return;
    else { fx_playv(FX_CLICK, 0.4f, 1); return; }
    dirty = true;
}

void game_circuit(void)
{
    if (!mat) mat = heap_caps_malloc(NNODE * (NNODE + 1) * sizeof(float), MALLOC_CAP_SPIRAM);
    if (!mat) return;
    load();
    say("Build a circuit! The demo: flip the switch, hold the button");
    fx_start();
    dirty = true;
    bool touch_prev = false;
    int touch_r = -1, touch_c = -1;
    int64_t last = millis();
    while (1)
    {
        int64_t now = millis();
        float dt = (now - last) / 1000.0f;
        last = now;
        if (dt > 0.05f) dt = 0.05f;
        input_event_t ev = input_poll();
        if (ev == EV_EXIT) { save(); fx_stop(); exit_to_bootmenu(); }
        bool a_down = input_click_held();
        // the push button under the cursor is pressed while A is held
        bool want_down = false;
        if (a_down && b[cur_r][cur_c].type == P_BUTTON) want_down = true;
        int tx, ty;
        bool td = touch_enabled() && touch_read(&tx, &ty);
        if (td)
        {
            int c = (tx - OX) / CS, r = (ty - OY) / CS;
            if (ty >= OY && ty < OY + NR * CS && tx >= OX && c < NC)
            {
                if (!touch_prev) { cur_c = c; cur_r = r; touch_c = c; touch_r = r; if (b[r][c].type != P_BUTTON) use_or_place(c, r); }
                if (b[r][c].type == P_BUTTON && r == touch_r && c == touch_c) want_down = true;
            }
            else if (!touch_prev && ty >= H - 22) { sel = tx < W / 2 ? (sel + NPART - 3) % (NPART - 1) + 1 : sel % (NPART - 1) + 1; fx_play(FX_CLICK); }
        }
        touch_prev = td;
        for (int r = 0; r < NR; r++)
            for (int c = 0; c < NC; c++)
                if (b[r][c].type == P_BUTTON)
                {
                    bool on = want_down && r == cur_r && c == cur_c;
                    if (on != b[r][c].on) { b[r][c].on = on; dirty = true; fx_playv(FX_CLICK, 0.5f, on ? 1.2f : 0.9f); }
                }
        if (ev == EV_UP) cur_r = (cur_r + NR - 1) % NR;
        else if (ev == EV_DOWN) cur_r = (cur_r + 1) % NR;
        else if (ev == EV_LEFT) cur_c = (cur_c + NC - 1) % NC;
        else if (ev == EV_RIGHT) cur_c = (cur_c + 1) % NC;
        else if (ev == EV_SELECT) use_or_place(cur_c, cur_r);
        else if (ev == EV_OPTION) { sel = sel % (NPART - 1) + 1; fx_play(FX_CLICK); }
        // B removes, GPIO3 turns, START = menu (read the pins: B and GPIO3 both send EV_STOP)
        static bool kb_prev = true, kst_prev = true;
        bool kb = gpio_get_level(PIN_BTN_B) == 0, kst = gpio_get_level(PIN_BTN_START) == 0;
        if (kb && !kb_prev && b[cur_r][cur_c].type) { b[cur_r][cur_c] = (cell_t){0}; fx_play(FX_DIG); dirty = true; }
        kb_prev = kb;
        bool menu = kst && !kst_prev;
        kst_prev = kst;
        if (menu)
        {
            kst_prev = true;
            fx_stop();
            static const char *a[] = {"Back to building", "Clear the board", "Save and quit"};
            int r = ui_ask("Circuit Lab", "Saved in /circuits on the SD card", a, 3);
            if (r == 1) { memset(b, 0, sizeof(b)); dirty = true; }
            else if (r == 2) { save(); break; }
            fx_start();
            last = millis();
            continue;
        }
        if (ev == EV_UP || ev == EV_DOWN || ev == EV_LEFT || ev == EV_RIGHT) fx_playv(FX_CLICK, 0.25f, 1.5f);
        // GPIO3 = turn the part
        static bool k3_prev = true;
        bool k3 = gpio_get_level(PIN_BTN_STOP) == 0;
        if (k3 && !k3_prev && is_part(b[cur_r][cur_c].type)) { b[cur_r][cur_c].rot = (b[cur_r][cur_c].rot + 1) & 3; fx_play(FX_SWOOSH); dirty = true; }
        k3_prev = k3;

        if (dirty) { solve(); dirty = false; }
        // sounds and moving things
        float buzz = 0, motor = 0;
        for (int r = 0; r < NR; r++)
            for (int c = 0; c < NC; c++)
            {
                cell_t *e = &b[r][c];
                if (!is_part(e->type)) continue;
                e->ph += dt * fminf(6, fabsf(e->i) * 60) * (e->i < 0 ? -1 : 1);
                if (e->type == P_MOTOR) { e->ph += dt * e->i * 40; motor = fmaxf(motor, fabsf(e->i)); }
                if (e->type == P_BUZZER && fabsf(e->i) > 0.004f) buzz = fmaxf(buzz, fabsf(e->i));
            }
        fx_hum(0, 2200, buzz > 0 ? fminf(0.25f, buzz * 8) : 0, 1);
        fx_hum(1, 60 + motor * 240, motor > 0.01f ? fminf(0.3f, motor * 0.6f) : 0, 2);
        if (short_now) { hot_t += dt; if ((int)(hot_t * 3) != (int)((hot_t - dt) * 3)) fx_playv(FX_SIZZLE, 0.5f, 1); } else hot_t = 0;
        if (msg_t > 0) msg_t -= dt;
        draw();
        lcd_flush();
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    fx_stop();
}
