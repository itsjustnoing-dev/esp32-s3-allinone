// Sorcery Clash: a DOOM-style 3D arena (a raycaster, like Wolfenstein/DOOM) where you train
// against a dummy with star-sorcery moves. The walls are 3D; the dummy, orbs and sparks
// are flat pictures that always turn to face you (like the monsters in DOOM).
//
//   Stick: walk + turn      A: punch (4-hit combo)      Joystick click: dash
//   Hold B + stick: moves 1-4 (Up, Right, Down, Left)   GPIO3: special (blink / call the orb back)
//   SELECT: ult when the bar is full (new moves)   START: pause
// Three fighters: Star Sorcerer (orbs), Brawler (perfect strikes, ult Extreme Focus), Oni (slashes and fire).
#include "games.h"
#include "touch.h"
#include "synth.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include <math.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#define W SCREEN_W
#define H SCREEN_H
#define FOVK 0.66f           // camera plane length (about 66 degrees wide)
#define PI_F 3.14159265f

// ---------------------------------------------------------------- the arena (16 x 16 squares)
// 1 stone, 2 wooden dojo wall, 3 red pillar, 4 banner
#define MW 16
#define MH 16
static const char *MAP[MH] = {
    "1112221441222111",
    "1..............1",
    "1..............1",
    "2...3......3...2",
    "2..............2",
    "1..............1",
    "1..............1",
    "4..............4",
    "4..............4",
    "1..............1",
    "1..............1",
    "2..............2",
    "2...3......3...2",
    "1..............1",
    "1..............1",
    "1112221441222111",
};
static int cell(int x, int y)
{
    if (x < 0 || y < 0 || x >= MW || y >= MH) return 1;
    char c = MAP[y][x];
    return c == '.' ? 0 : c - '0';
}
static bool solid(float x, float y) { return cell((int)x, (int)y) != 0; }

// ---------------------------------------------------------------- colours
static inline uint16_t sw16(uint16_t c) { return (uint16_t)((c >> 8) | (c << 8)); }
static uint16_t rgb(int r, int g, int b)
{
    r = r < 0 ? 0 : r > 255 ? 255 : r;
    g = g < 0 ? 0 : g > 255 ? 255 : g;
    b = b < 0 ? 0 : b > 255 ? 255 : b;
    return RGB(r, g, b);
}
static uint16_t blend(uint16_t a, uint16_t b, int al)   // al 0..256: how much of b
{
    uint16_t x = sw16(a), y = sw16(b);
    int ia = 256 - al;
    int r = ((x >> 11) * ia + (y >> 11) * al) >> 8;
    int g = (((x >> 5) & 63) * ia + ((y >> 5) & 63) * al) >> 8;
    int bl = ((x & 31) * ia + (y & 31) * al) >> 8;
    return sw16((uint16_t)(r << 11 | g << 5 | bl));
}
static uint32_t hsh(uint32_t x)
{
    x ^= x >> 16; x *= 0x7feb352d; x ^= x >> 15; x *= 0x846ca68b; x ^= x >> 16;
    return x;
}

// ---------------------------------------------------------------- wall textures (made from math)
#define TS 32
#define NT 5                 // stone, wood, pillar, banner, space (domain)
#define NL 8                 // darkness levels
static uint16_t *tex;        // [NT][NL][TS*TS]

static void stone_px(int x, int y, int *r, int *g, int *b)
{
    int row = y / 8, off = (row & 1) * 8, bx = (x + off) % 16;
    bool mortar = (y % 8 == 7) || bx == 15;
    int n = (int)(hsh(x * 31 + y * 977) % 20) - 10;
    int bid = (int)(hsh(row * 13 + ((x + off) / 16) * 7 + 5) % 26);
    if (mortar) { *r = 46 + n / 2; *g = 44 + n / 2; *b = 50 + n / 2; }
    else { *r = 88 + bid + n; *g = 86 + bid + n; *b = 96 + bid + n; }
}

static bool make_textures(void)
{
    if (tex) return true;
    size_t sz = NT * NL * TS * TS * sizeof(uint16_t);
    tex = heap_caps_malloc(sz, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!tex) tex = heap_caps_malloc(sz, MALLOC_CAP_SPIRAM);
    if (!tex) return false;
    for (int t = 0; t < NT; t++)
        for (int y = 0; y < TS; y++)
            for (int x = 0; x < TS; x++)
            {
                int r, g, b;
                int n = (int)(hsh(x * 7 + y * 131 + t * 9973) % 16) - 8;
                if (t == 0) stone_px(x, y, &r, &g, &b);
                else if (t == 1)
                {
                    // dojo wall: dark beams top and bottom, planks in the middle
                    if (y < 4 || y > 27) { r = 64 + n; g = 40 + n; b = 26 + n / 2; if (y == 3 || y == 28) { r -= 25; g -= 18; b -= 12; } }
                    else if (y == 15 || y == 16) { r = 70; g = 46; b = 30; }
                    else
                    {
                        float grain = sinf(x * 1.7f + y * 0.15f + (x / 8) * 2.0f) * 10;
                        r = 156 + n + (int)grain; g = 110 + n + (int)grain; b = 66 + n / 2;
                        if (x % 8 == 0) { r -= 50; g -= 38; b -= 26; }
                    }
                }
                else if (t == 2)
                {
                    // red lacquered pillar with gold bands
                    float f = 0.55f + 0.45f * sinf(PI_F * x / (TS - 1));
                    if ((y >= 3 && y <= 5) || (y >= 26 && y <= 28)) { r = (int)(225 * f); g = (int)(178 * f); b = (int)(64 * f); }
                    else { r = (int)((178 + n) * f); g = (int)((34 + n / 2) * f); b = (int)((30 + n / 2) * f); }
                }
                else if (t == 3)
                {
                    // stone with a purple banner and a star sign
                    stone_px(x, y, &r, &g, &b);
                    if (x >= 7 && x <= 24 && y >= 1 && y <= 29)
                    {
                        bool edge = x == 7 || x == 24 || y == 1 || y == 29;
                        if (edge) { r = 214; g = 172; b = 70; }
                        else { r = 74 + n; g = 30 + n / 2; b = 118 + n; }
                        float dx = x - 15.5f, dy = y - 13.5f, d = sqrtf(dx * dx + dy * dy);
                        float ang = atan2f(dy, dx);
                        float star = 3.0f + 2.6f * cosf(ang * 5);   // a 5-point star
                        if (d < star) { r = 255; g = 236; b = 170; }
                        else if (d > 6.2f && d < 7.4f) { r = 214; g = 172; b = 70; }
                        if (y >= 23 && y <= 26 && x >= 10 && x <= 21 && (x + y) % 3 == 0) { r = 214; g = 172; b = 70; }
                    }
                }
                else
                {
                    // deep space: dark blue-purple with stars
                    uint32_t hv = hsh(x * 977 + y * 31 + 4242);
                    r = 10 + (int)(10 * sinf(y * 0.3f)); g = 6; b = 26 + (int)(14 * sinf(x * 0.2f + y * 0.1f));
                    if (hv % 37 == 0) { r = 255; g = 255; b = 255; }
                    else if (hv % 37 == 1) { r = 150; g = 190; b = 255; }
                    else if (hv % 37 == 2) { r = 210; g = 140; b = 255; }
                }
                for (int l = 0; l < NL; l++)
                {
                    float f = 1.0f - 0.105f * l;
                    if (t == 4) f = 1.0f - 0.05f * l;
                    tex[(t * NL + l) * TS * TS + y * TS + x] = rgb((int)(r * f), (int)(g * f), (int)(b * f));
                }
            }
    return true;
}

// ---------------------------------------------------------------- game state

static float px, py, pa, dirx, diry, plx, ply;   // player position, angle, view
static int hz;                                   // horizon row (moves with bob and shake)
static EXT_RAM_BSS_ATTR float zbuf[W];
static float bob_ph, bob_amt, shake;

#define DHP 150                  // the dummy's health
#define LOW_HP (DHP * 3 / 10)    // dummy this low: the MAX moves turn into their special versions

typedef struct {
    float x, y, z, vx, vy, vz;
    float tilt, tv, flash, squash;
    int hp, side;
    float respawn, pull_t, burn, burn_tick;
} dummy_t;
static dummy_t d;

enum { K_BLUE, K_RED, K_PURPLE, K_MAXBLUE, K_MAXRED, K_NOVA, K_SLASH, K_FIRE };
typedef struct { bool on, hit, back, carry; int k; float x, y, z, vx, vy, life, r, hold, tick, snd; } orb_t;
#define MAXO 8
static orb_t orbs[MAXO];

typedef struct { float x, y, z, vx, vy, vz, life, max; uint16_t c; } part_t;
#define MAXP 120
static EXT_RAM_BSS_ATTR part_t parts[MAXP];

enum { A_NONE, A_PUNCH, A_FLURRY, A_KICK, A_PULL, A_BURST, A_MAXBLUE, A_MAXRED, A_LANCE, A_AWAKEN, A_DOMAIN, A_STRIKE,
       A_DFIST, A_SKICK, A_RUSH, A_SLAM, A_PCOMBO, A_FINAL, A_SLASH, A_REND, A_CLAWS, A_GRAB, A_STORM, A_FIREARROW, A_LUNGE };
static int act, act_stage, m1, punch_hand, cut_chars;
static float act_t, act_len, m1_reset, punch_lock;
static float cd[4], spc_cd;
static const char *move_key[4] = {"C+Up", "C+Right", "C+Down", "C+Left"};
static float meter, awake_t, domain_t, dash_t, dash_cd, dash_dir, php;
static bool domain_used, meter_dinged, low_told;
static int combo;
static float combo_t, flash_t, banner_t, shat_t, hint_t;
static uint16_t flash_col, banner_col;
static char banner[32], hint[48];
static uint16_t *shot;           // the old picture that shatters like glass when you blink

#define DOMAIN_LEN 8.0f
#define CUT_LEN 3.6f             // the awakening cut-scene
#define SPC_CD 6.0f
#define SHAT_LEN 0.5f
static bool awk(void) { return awake_t > 0; }
// ---------------------------------------------------------------- the fighters
#define NCH 3
static int ch;                   // 0 Star Sorcerer, 1 Brawler, 2 Oni
static const char *ch_name[NCH] = {"Star Sorcerer", "Brawler", "Oni"};
static const char *ch_about[NCH] = {"Orbs that pull, push and explode", "Fists, kicks and PERFECT STRIKES", "Slashes, claws and fire"};
static const char *ult_name[NCH] = {"STAR SIGHT", "EXTREME FOCUS", "DEMON KING"};
static const char *cut_a[NCH] = {"ALRIGHT...", "BREATHE...", "HEH HEH..."};
static const char *cut_b[NCH] = {"...NO MORE HOLDING BACK.", "...I CAN SEE EVERYTHING NOW.", "...KNEEL, WEAKLING."};
static const uint16_t ch_col[NCH] = {HEX(0xC8A8FF), HEX(0xFF8C5A), HEX(0xFF5060)};
static const uint16_t ult_col[NCH] = {HEX(0x8FE0FF), HEX(0xFFB040), HEX(0xFF3048)};
static const uint16_t cut_tint[NCH] = {HEX(0x2060FF), HEX(0xFF5020), HEX(0x900010)};
static const float awake_len[NCH] = {60, 45, 60};
static const char *spc_name[NCH] = {"Blink", "Lunge", "Pounce"};
static const float cd_norm[NCH][4] = {{6, 7, 8, 8}, {5, 6, 7, 9}, {4, 6, 7, 9}};
static const float cd_awk[NCH][4] = {{9, 9, 20, 1}, {6, 10, 6, 18}, {6, 8, 12, 1}};
static const char *name_norm[NCH][4] = {{"Barrage", "2x Kick", "Gravity", "Blast"},
                                        {"Late Fist", "Spin Kick", "Rush", "Slam"},
                                        {"Slash", "Rend", "Claws", "Grab"}};
static const char *name_awk[NCH][4] = {{"MAX Grav", "MAX Blast", "Lance", "Domain"},
                                       {"Focus", "Perfect x3", "Rush", "Final Hit"},
                                       {"Storm", "MAX Rend", "Fire Arrow", "Domain"}};
static const char *full_norm[NCH][4] = {{"Fist Barrage", "Double Kick", "Gravity Pull", "Blast Orb"},
                                        {"Late Fist", "Spin Kick", "Rush Uppercut", "Ground Slam"},
                                        {"Slash Wave", "Rend", "Claw Combo", "Demon Grab"}};
static const char *full_awk[NCH][4] = {{"MAX Gravity", "MAX Blast", "Star Lance", "Domain: Starfield"},
                                       {"Focus Barrage", "Perfect Combo", "Rush Uppercut", "Final Focus"},
                                       {"Slash Storm", "MAX Rend", "Fire Arrow", "Domain: Blade Temple"}};
static const uint16_t mcn[NCH][4] = {{HEX(0xFFFFFF), HEX(0xFFB454), HEX(0x5AA9FF), HEX(0xFF6050)},
                                     {HEX(0x60A0FF), HEX(0xFFB454), HEX(0xFF8C5A), HEX(0xC8A880)},
                                     {HEX(0xFFFFFF), HEX(0xFF6070), HEX(0xFF9090), HEX(0xC06080)}};
static const uint16_t mca[NCH][4] = {{HEX(0x6A8CFF), HEX(0xFF4030), HEX(0xB98CFF), HEX(0xD8B8FF)},
                                     {HEX(0xFF4060), HEX(0xFF3050), HEX(0xFF8C5A), HEX(0xFF2040)},
                                     {HEX(0xFFC0C8), HEX(0xFF3048), HEX(0xFF9030), HEX(0xD02040)}};
static bool has_domain(void) { return ch != 1; }

static float mark_t[6], mark_a[6];       // slash marks across the dummy
static int dsx = -1, dsy, dsh;           // where the dummy is on the screen
static bool perfect_press;               // punched right on the beat (Extreme Focus)
static float focus_last, dom_tick;

static void move_player(float mx, float my);
static void line(uint16_t *fb, int x0, int y0, int x1, int y1, uint16_t c);
static void draw_slash(uint16_t *fb, orb_t *o);

// ---------------------------------------------------------------- sound effects (own little mixer)

enum { S_SWING, S_HIT, S_HEAVY, S_PULL, S_CHARGE, S_BOOM, S_LCHARGE, S_LANCE, S_DASH,
       S_AWAKEN, S_DOMAIN, S_BREAK, S_SLAM, S_DING, S_FIZZLE,
       S_SHATTER, S_HOLE, S_MAXRED, S_CRACKLE, S_NUKE, S_CRIT, S_RECALL, S_BLIP, S_KICK, S_SLASH, S_FIRE, S_BEAT };
static const float snd_len[] = {0.11f, 0.15f, 0.34f, 0.55f, 0.4f, 0.75f, 1.15f, 1.4f, 0.22f,
                                1.4f, DOMAIN_LEN, 0.55f, 0.28f, 0.55f, 0.3f,
                                0.5f, 3.0f, 0.9f, 1.0f, 2.2f, 0.7f, 0.5f, 0.035f, 0.2f, 0.16f, 1.0f, 0.18f};

#define SQ 16
static volatile uint8_t sq_buf[SQ];
static volatile int sq_head, sq_tail;
static void play(int s)
{
    int h = sq_head, n = (h + 1) % SQ;
    if (n == sq_tail) return;
    sq_buf[h] = (uint8_t)s;
    __sync_synchronize();
    sq_head = n;
}

typedef struct { bool on; int type; float t, dur, ph, ph2, lp, lp2; uint32_t rng; } voice_t;
#define NV 10
static voice_t vo[NV];

static inline float fsin(float ph)          // ph in turns -> about sin
{
    ph -= (int)ph;
    float x = ph * 2 - 1;
    return 4 * x * (1 - fabsf(x));
}
static inline float noise(voice_t *v)
{
    v->rng ^= v->rng << 13; v->rng ^= v->rng >> 17; v->rng ^= v->rng << 5;
    return (int32_t)v->rng * (1.0f / 2147483648.0f);
}

static void voice_start(int type)
{
    int best = 0;
    float most = -1;
    for (int i = 0; i < NV; i++)
    {
        if (!vo[i].on) { best = i; most = 2; break; }
        float p = vo[i].t / vo[i].dur;
        if (p > most) { most = p; best = i; }
    }
    voice_t *v = &vo[best];
    *v = (voice_t){true, type, 0, snd_len[type], 0, 0, 0, 0, 0x9E3779B9u ^ (uint32_t)(type * 7919 + best * 104729)};
}

static float voice_sample(voice_t *v)
{
    const float FS = SFX_RATE;
    float t = v->t, p = t / v->dur, q = 1 - p, s = 0;
    switch (v->type)
    {
    case S_SWING: {
        float k = 0.05f + 0.35f * p;
        v->lp += k * (noise(v) - v->lp);
        s = v->lp * sinf(PI_F * p) * 0.9f;
    } break;
    case S_HIT: {
        v->ph += (55 + 120 * q) / FS;
        s = fsin(v->ph) * q * q * 1.1f;
        if (t < 0.025f) s += noise(v) * (1 - t / 0.025f) * 0.7f;
    } break;
    case S_SLAM:
    case S_HEAVY: {
        float f0 = v->type == S_SLAM ? 30 : 38;
        v->ph += (f0 + 80 * q * q) / FS;
        v->lp += 0.12f * (noise(v) - v->lp);
        s = fsin(v->ph) * powf(q, 1.5f) * 1.3f + v->lp * q * q * q * 1.6f;
        if (t < 0.02f) s += noise(v) * 0.6f;
    } break;
    case S_PULL: {
        v->ph += (720 - 540 * p) / FS;
        v->ph2 += 16 / FS;
        v->lp += 0.04f * (noise(v) - v->lp);
        s = (fsin(v->ph) * 0.45f * (0.65f + 0.35f * fsin(v->ph2)) + v->lp * 0.5f) * sinf(PI_F * p);
    } break;
    case S_CHARGE: {
        v->ph += (220 + 760 * p) / FS;
        v->ph2 += (440 + 1520 * p) / FS;
        float a = p < 0.25f ? p * 4 : 1;
        s = (fsin(v->ph) * 0.3f + fsin(v->ph2) * 0.12f) * a;
    } break;
    case S_BOOM: {
        v->lp += 0.07f * (noise(v) - v->lp);
        v->ph += (40 + 40 * q) / FS;
        s = v->lp * q * q * 2.4f + fsin(v->ph) * q * 0.9f;
        if (t < 0.02f) s += noise(v) * 0.8f;
    } break;
    case S_LCHARGE: {
        v->ph += (300 + 300 * p) / FS;
        v->ph2 += (900 - 300 * p) / FS;
        v->lp += 0.5f * (noise(v) - v->lp);
        s = (fsin(v->ph) * 0.28f + fsin(v->ph2) * 0.2f + (noise(v) - v->lp) * 0.08f) * p;
    } break;
    case S_LANCE: {
        v->ph += (140 - 95 * p) / FS;
        v->ph2 += 45 / FS;
        float sq = fsin(v->ph) > 0 ? 1.0f : -1.0f;
        v->lp += 0.15f * (sq * 0.4f + noise(v) * 0.9f - v->lp);
        s = v->lp * q * 1.6f + fsin(v->ph2) * q * q * 0.8f;
    } break;
    case S_DASH: {
        v->lp += 0.25f * (noise(v) - v->lp);
        v->lp2 += 0.05f * (v->lp - v->lp2);
        s = (v->lp - v->lp2) * sinf(PI_F * p) * 1.3f;
    } break;
    case S_AWAKEN: {
        static const float notes[6] = {262, 330, 392, 523, 659, 784};
        int i = (int)(t / 0.14f);
        if (i > 5) i = 5;
        v->ph += notes[i] / FS;
        v->ph2 += notes[i] * 2.005f / FS;
        s = (fsin(v->ph) * 0.32f + fsin(v->ph2) * 0.12f) * (1 - p * 0.6f);
        if (p > 0.85f) s *= (1 - p) / 0.15f;
    } break;
    case S_DOMAIN: {
        v->ph += 55 / FS;
        v->ph2 += 82.6f / FS;
        float a = t < 0.4f ? t / 0.4f : 1;
        if (v->dur - t < 0.6f) a = (v->dur - t) / 0.6f;
        v->lp += 0.6f * (noise(v) - v->lp);
        float ping = ((int)(t * 6) % 5 == 0) ? fsin(t * 2093) * 0.06f : 0;
        s = (fsin(v->ph) * 0.45f + fsin(v->ph2) * 0.25f + (noise(v) - v->lp) * 0.03f + ping) * a;
    } break;
    case S_BREAK: {
        float crack = ((int)(t * 45) % 3 == 0) ? 1.0f : 0.15f;
        v->ph += 80 / FS;
        s = noise(v) * crack * q * q * 0.9f + fsin(v->ph) * q * 0.6f;
    } break;
    case S_DING: {
        v->ph += 1318 / FS;
        v->ph2 += 1976 / FS;
        s = (fsin(v->ph) * 0.25f + fsin(v->ph2) * 0.12f) * q * q;
    } break;
    case S_FIZZLE: {
        v->lp += 0.3f * (noise(v) - v->lp);
        s = (noise(v) - v->lp) * q * 0.35f;
    } break;
    case S_SHATTER: {
        v->lp += 0.6f * (noise(v) - v->lp);
        float hn = noise(v) - v->lp;
        float crack = ((hsh((uint32_t)(t * 900)) & 3) == 0) ? 1.0f : 0.25f;
        v->ph += 3150 / FS;
        v->ph2 += 4730 / FS;
        s = hn * crack * q * q * 1.2f + (fsin(v->ph) * 0.2f + fsin(v->ph2) * 0.14f) * q * q * q;
    } break;
    case S_HOLE: {
        float a = t < 0.3f ? t / 0.3f : 1;
        if (v->dur - t < 0.5f) a = (v->dur - t) / 0.5f;
        v->ph2 += 2.5f / FS;
        v->ph += (38 + 14 * fsin(v->ph2)) / FS;
        v->lp += 0.03f * (noise(v) - v->lp);
        s = (fsin(v->ph) * 0.55f + v->lp * 1.3f) * a;
    } break;
    case S_MAXRED: {
        v->ph += (1900 * q * q + 90) / FS;
        float sq2 = fsin(v->ph) > 0 ? 0.35f : -0.35f;
        v->lp += 0.08f * (noise(v) - v->lp);
        s = sq2 * q * q * q + v->lp * q * 1.5f;
    } break;
    case S_CRACKLE: {
        uint32_t hv = hsh((uint32_t)(t * 2500) + 77);
        float pop = (hv % 9 == 0) ? noise(v) * 1.1f : 0;
        v->ph += 120 / FS;
        s = pop + fsin(v->ph) * 0.12f;
        if (v->dur - t < 0.1f) s *= (v->dur - t) / 0.1f;
    } break;
    case S_NUKE: {
        v->lp += 0.04f * (noise(v) - v->lp);
        v->ph += (28 + 30 * q) / FS;
        uint32_t hv = hsh((uint32_t)(t * 1800) + 5);
        float pop = (hv % 7 == 0) ? noise(v) * q : 0;
        s = v->lp * powf(q, 1.3f) * 3.2f + fsin(v->ph) * q * 1.0f + pop * 0.7f;
        if (t < 0.03f) s += noise(v);
    } break;
    case S_CRIT: {
        v->ph += 1600 / FS;
        v->ph2 += (50 + 60 * q) / FS;
        s = fsin(v->ph) * q * q * q * 0.35f + fsin(v->ph2) * q * 1.2f;
        if (t < 0.04f) s += noise(v) * 1.2f;
    } break;
    case S_RECALL: {
        v->ph += (300 + 1300 * p) / FS;
        s = fsin(v->ph) * 0.3f * sinf(PI_F * p);
    } break;
    case S_BLIP: {
        v->ph += 880 / FS;
        s = (fsin(v->ph) > 0 ? 0.13f : -0.13f) * q;
    } break;
    case S_KICK: {
        v->lp += 0.2f * (noise(v) - v->lp);
        v->ph += (70 + 60 * q) / FS;
        s = v->lp * sinf(PI_F * p) * 0.8f + (p > 0.4f ? fsin(v->ph) * q * 0.6f : 0);
    } break;
    case S_SLASH: {
        v->lp += (0.1f + 0.6f * p) * (noise(v) - v->lp);
        v->ph += (2400 - 1800 * p) / FS;
        s = (noise(v) - v->lp) * q * q * 1.1f + fsin(v->ph) * q * q * 0.12f;
    } break;
    case S_FIRE: {
        v->lp += 0.12f * (noise(v) - v->lp);
        uint32_t hv = hsh((uint32_t)(t * 1500) + 9);
        float pop = (hv % 11 == 0) ? noise(v) * 0.6f : 0;
        s = (v->lp * 1.6f + pop) * (p < 0.1f ? p * 10 : q);
    } break;
    case S_BEAT: {
        v->ph += (45 + 30 * q) / FS;
        s = fsin(v->ph) * q * q * 0.9f;
    } break;
    }
    v->t += 1.0f / FS;
    if (v->t >= v->dur) v->on = false;
    return s;
}

static void audio(int16_t *buf, int frames)
{
    while (sq_tail != sq_head)
    {
        voice_start(sq_buf[sq_tail]);
        sq_tail = (sq_tail + 1) % SQ;
    }
    bool on = sfx_enabled();
    for (int i = 0; i < frames; i++)
    {
        float m = 0;
        for (int k = 0; k < NV; k++)
            if (vo[k].on) m += voice_sample(&vo[k]);
        int16_t s = on ? syn_out(m * 0.75f) : 0;
        buf[i * 2] = buf[i * 2 + 1] = s;
    }
}

// ---------------------------------------------------------------- effects helpers

static int free_part(void)
{
    for (int i = 0; i < MAXP; i++) if (parts[i].life <= 0) return i;
    return rnd(MAXP);
}

static void spark(float x, float y, float z, uint16_t c, int n, float speed)
{
    for (int k = 0; k < n; k++)
    {
        int i = free_part();
        float a = rnd(628) / 100.0f, up = rnd(100) / 100.0f;
        float s = speed * (0.4f + rnd(100) / 160.0f);
        parts[i] = (part_t){x, y, z, cosf(a) * s, sinf(a) * s, up * speed * 1.2f, 0.35f + rnd(40) / 100.0f, 0, c};
        parts[i].max = parts[i].life;
    }
}

// a spark that flies into a point (for the black hole)
static void spiral(float x, float y, float z, uint16_t c)
{
    int i = free_part();
    float a = rnd(628) / 100.0f, r = 1.0f + rnd(80) / 100.0f;
    parts[i] = (part_t){x + cosf(a) * r, y + sinf(a) * r, z + (rnd(60) - 30) / 100.0f,
                        -cosf(a) * r * 2.6f - sinf(a) * 1.2f, -sinf(a) * r * 2.6f + cosf(a) * 1.2f, 1.2f, 0.38f, 0.38f, c};
}

static void show_banner(const char *s, uint16_t c)
{
    snprintf(banner, sizeof(banner), "%s", s);
    banner_col = c;
    banner_t = 1.6f;
}
static void show_hint(const char *s)
{
    snprintf(hint, sizeof(hint), "%s", s);
    hint_t = 2.0f;
}

static float dummy_dist(void) { return sqrtf((d.x - px) * (d.x - px) + (d.y - py) * (d.y - py)); }

// is the dummy in front of us, closer than range, within `cone` radians?
static bool in_front(float range, float cone)
{
    float dx = d.x - px, dy = d.y - py, dist = sqrtf(dx * dx + dy * dy);
    if (dist > range || dist < 0.01f) return dist <= range;
    float dot = (dx * dirx + dy * diry) / dist;
    return dot >= cosf(cone);
}

static void hit_dummy(float dmg, float kx, float ky, float kz, float tk, int snd, uint16_t col)
{
    if (d.hp <= 0) return;
    if (domain_t > 0) dmg *= 1.4f;
    int di = (int)(dmg + 0.5f);
    if (di < 1) di = 1;
    d.hp -= di;
    combo++;
    combo_t = 2.5f;
    if (!awk() && act != A_AWAKEN)
    {
        meter += di * 0.9f;
        if (meter >= 100) { meter = 100; if (!meter_dinged) { meter_dinged = true; play(S_DING); show_hint("Your ult bar is full: press D!"); } }
    }
    if (awk() && !low_told && d.hp > 0 && d.hp <= LOW_HP) { low_told = true; show_hint("Low HP! MAX Gravity / MAX Blast are special now"); }
    d.flash = 0.12f;
    d.side = -d.side;
    d.tv += tk * d.side;
    d.squash = 0.14f;
    if (domain_t <= 0)
    {
        d.vx += kx; d.vy += ky;
        if (kz > 0) { d.vz = kz; if (d.z <= 0) d.z = 0.01f; }
    }
    spark(d.x, d.y, 0.55f + d.z, col, 6 + di / 2, 2.5f);
    shake = fmaxf(shake, di >= 10 ? 6 : 2);
    play(snd);
    if (d.hp <= 0)
    {
        d.hp = 0;
        d.respawn = 3.0f;
        d.tv += 5.0f * d.side;
        play(S_BREAK);
        spark(d.x, d.y, 0.5f, HEX(0xC8A070), 16, 3);
        show_banner("KNOCKED OUT!", C_YELLOW);
    }
}

static void hurt_player(float dmg)
{
    php -= dmg;
    flash_t = 0.35f; flash_col = C_RED;
    shake = 9;
    play(S_BOOM);
    if (php <= 0)
    {
        php = 100;
        awake_t = 0; domain_t = 0;
        px = 8.0f; py = 12.5f; pa = -PI_F / 2;
        show_banner("YOU FAINTED", C_RED);
    }
}

// a blast: hurts the dummy if it is close enough, pushes it away from the middle
static void explode(float x, float y, float z, float radius, float dmg, int snd, uint16_t col, int n)
{
    spark(x, y, z, col, n, 2.5f + radius);
    spark(x, y, z, C_WHITE, n / 3, 1.5f + radius);
    float dx = d.x - x, dy = d.y - y, dist = sqrtf(dx * dx + dy * dy);
    if (d.hp > 0 && dist < radius)
    {
        float ux = dist > 0.05f ? dx / dist : dirx, uy = dist > 0.05f ? dy / dist : diry;
        float k = 1 - 0.5f * dist / radius;
        hit_dummy(dmg * k, ux * (6 + radius * 3), uy * (6 + radius * 3), 3 + radius, 10 + radius * 2, snd, col);
    }
    else play(snd);
    shake = fmaxf(shake, 3 + radius * 3);
}

static void nova_boom(float x, float y, float z)
{
    explode(x, y, z, 3.2f, 38, S_NUKE, HEX(0xFF5030), 40);
    spark(x, y, z, HEX(0xFFE0A0), 20, 6);
    flash_t = 0.6f; flash_col = HEX(0xFFE8D0);
    shake = 15;
    show_banner("SUPERNOVA!", HEX(0xFF8060));
}

// ---------------------------------------------------------------- moves

static void start_act(int a, float len)
{
    act = a;
    act_t = 0;
    act_len = len;
    act_stage = 0;
}

static orb_t *new_orb(int k, float x, float y, float z, float vx, float vy, float life, float r)
{
    for (int i = 0; i < MAXO; i++)
        if (!orbs[i].on)
        {
            orbs[i] = (orb_t){.on = true, .k = k, .x = x, .y = y, .z = z, .vx = vx, .vy = vy, .life = life, .r = r};
            return &orbs[i];
        }
    return NULL;
}

// ---------------------------------------------------------------- Brawler and Oni helpers

static void add_mark(void)
{
    int i = 0;
    for (int k = 0; k < 6; k++) if (mark_t[k] < mark_t[i]) i = k;
    mark_t[i] = 0.25f;
    mark_a[i] = (rnd(160) - 80) * PI_F / 180;
}

static float focus_phase(void) { return fmodf(millis() / 1000.0f, 0.9f) / 0.9f; }
static bool focus_window(float p) { return p > 0.84f || p < 0.06f; }

static void perfect_strike(float dmg, float kb)
{
    if (d.hp <= 0) return;
    hit_dummy(dmg * 2.5f, dirx * kb, diry * kb, 3, 15, S_CRIT, HEX(0xFF2040));
    spark(d.x, d.y, 0.6f, HEX(0x100008), 16, 4);
    spark(d.x, d.y, 0.6f, HEX(0xFF2040), 16, 4.5f);
    flash_t = 0.3f; flash_col = HEX(0x200008);
    shake = 10;
    show_banner("PERFECT STRIKE!", HEX(0xFF4060));
}

// a Brawler hit: sometimes it becomes a PERFECT STRIKE (in Extreme Focus: on the beat = always)
static void bhit(float dmg, float kb, float kz, float tk, int snd, uint16_t col)
{
    bool perfect = awk() ? (perfect_press || rnd(100) < 15) : rnd(100) < 8;
    perfect_press = false;
    if (perfect) perfect_strike(dmg, kb + 4);
    else hit_dummy(dmg, dirx * kb, diry * kb, kz, tk, snd, col);
}

// run toward the dummy (and turn to it)
static void lunge_step(float dt, float speed)
{
    float dx = d.x - px, dy = d.y - py, dist = sqrtf(dx * dx + dy * dy);
    if (d.hp > 0 && dist < 9)
    {
        if (dist > 1.0f)
        {
            pa = atan2f(dy, dx); dirx = cosf(pa); diry = sinf(pa);
            move_player(dx / dist * speed * dt, dy / dist * speed * dt);
        }
    }
    else move_player(dirx * speed * dt, diry * speed * dt);
}

static void slash_wave(float ang)
{
    float c = cosf(pa + ang), s = sinf(pa + ang);
    new_orb(K_SLASH, px + c * 0.4f, py + s * 0.4f, 0.5f, c * 16, s * 16, 0.55f, 0.35f);
    play(S_SLASH);
}

static void brawler_oni_move(int m)
{
    if (ch == 1)
    {
        if (!awk())
        {
            if (m == 0) start_act(A_DFIST, 0.6f);
            else if (m == 1) start_act(A_SKICK, 0.55f);
            else if (m == 2) { start_act(A_RUSH, 0.6f); play(S_DASH); }
            else start_act(A_SLAM, 0.9f);
        }
        else
        {
            if (m == 0) start_act(A_FLURRY, 1.0f);
            else if (m == 1) start_act(A_PCOMBO, 1.0f);
            else if (m == 2) { start_act(A_RUSH, 0.6f); play(S_DASH); }
            else { start_act(A_FINAL, 1.5f); play(S_LCHARGE); }
        }
    }
    else
    {
        if (!awk())
        {
            if (m == 0) start_act(A_SLASH, 0.35f);
            else if (m == 1) start_act(A_REND, 0.45f);
            else if (m == 2) start_act(A_CLAWS, 0.8f);
            else start_act(A_GRAB, 0.9f);
        }
        else
        {
            if (m == 0) start_act(A_STORM, 0.7f);
            else if (m == 1) start_act(A_REND, 0.5f);
            else { start_act(A_FIREARROW, 1.3f); play(S_CHARGE); play(S_FIRE); }
        }
    }
}

// returns true if it handled the action
static bool update_act_bo(float dt)
{
    float t = act_t;
    switch (act)
    {
    case A_DFIST:   // a punch... and a second hit a moment later
        if (act_stage == 0 && t >= 0.1f)
        {
            act_stage = 1;
            play(S_SWING);
            if (in_front(1.45f, 0.55f) && d.hp > 0) { bhit(5, 0.5f, 0, 5, S_HIT, C_WHITE); act_stage = 2; }
        }
        if (act_stage == 2 && t >= 0.38f) { act_stage = 3; hit_dummy(7, dirx * 6, diry * 6, 2, 9, S_HEAVY, HEX(0x60A0FF)); spark(d.x, d.y, 0.6f, HEX(0x60A0FF), 10, 3); }
        return true;
    case A_SKICK:
        if (act_stage == 0 && t >= 0.2f) { act_stage = 1; play(S_KICK); if (in_front(1.7f, 0.6f)) bhit(9, 3, 6, 10, S_HEAVY, C_ORANGE); }
        return true;
    case A_RUSH:
    case A_LUNGE:
        if (t < 0.35f) lunge_step(dt, 12);
        else if (act_stage == 0)
        {
            act_stage = 1;
            bool near = d.hp > 0 && dummy_dist() < 1.7f;
            if (act == A_RUSH) { play(S_SWING); if (near) bhit(10, 1, 8, 10, S_HEAVY, C_ORANGE); }
            else if (ch == 1) { play(S_SWING); if (near) bhit(6, 4, 2, 8, S_HEAVY, C_ORANGE); }
            else { play(S_SLASH); if (near) { hit_dummy(8, dirx * 3, diry * 3, 1, 10, S_SLASH, C_WHITE); add_mark(); add_mark(); } }
        }
        return true;
    case A_SLAM:
        if (act_stage == 0 && t >= 0.5f)
        {
            act_stage = 1;
            for (int i = 0; i < 24; i++)
            {
                float a = i * 2 * PI_F / 24;
                spark(px + cosf(a) * 0.8f, py + sinf(a) * 0.8f, 0.05f, HEX(0xC8B890), 1, 2);
            }
            explode(px + dirx * 0.6f, py + diry * 0.6f, 0.1f, 2.4f, 12, S_BOOM, HEX(0xC8A880), 16);
        }
        return true;
    case A_PCOMBO:  // three perfect strikes in a row
    {
        int want = t >= 0.8f ? 3 : t >= 0.45f ? 2 : t >= 0.15f ? 1 : 0;
        while (act_stage < want)
        {
            act_stage++;
            punch_hand = act_stage & 1;
            play(S_SWING);
            if (in_front(1.7f, 0.6f)) perfect_strike(4, act_stage == 3 ? 10 : 1);
        }
    } return true;
    case A_FINAL:
        if (act_stage == 0 && t >= 1.1f)
        {
            act_stage = 1;
            lunge_step(0.08f, 12);
            play(S_SWING);
            if (in_front(2.3f, 0.6f)) { perfect_strike(16, 14); shake = 14; }
            else show_hint("Missed! Get closer first");
        }
        return true;
    case A_SLASH:
        if (act_stage == 0 && t >= 0.12f) { act_stage = 1; slash_wave(0); }
        return true;
    case A_STORM:
    {
        int want = t < 0.6f ? (int)(t / 0.12f) + 1 : 5;
        if (want > 5) want = 5;
        while (act_stage < want) { act_stage++; slash_wave((act_stage - 3) * 0.14f); }
    } return true;
    case A_REND:
        if (act_stage == 0 && t >= 0.15f)
        {
            act_stage = 1;
            play(S_SLASH);
            if (in_front(awk() ? 2.2f : 1.8f, 0.6f) && d.hp > 0)
            {
                hit_dummy(awk() ? 22 : 12, dirx * 4, diry * 4, 1, 12, S_SLASH, C_WHITE);
                add_mark(); add_mark(); add_mark();
                if (awk()) { add_mark(); spark(d.x, d.y, 0.6f, HEX(0xFF3048), 12, 3.5f); }
            }
        }
        return true;
    case A_CLAWS:
    {
        int want = t < 0.7f ? (int)(t / 0.11f) + 1 : 6;
        if (want > 6) want = 6;
        while (act_stage < want)
        {
            act_stage++;
            play(S_SLASH);
            if (in_front(1.6f, 0.6f)) { hit_dummy(act_stage == 6 ? 5 : 3, dirx * (act_stage == 6 ? 5 : 0.3f), diry * (act_stage == 6 ? 5 : 0.3f), 0, 4, S_HIT, C_WHITE); add_mark(); }
        }
    } return true;
    case A_GRAB:
        if (act_stage == 0)
        {
            if (d.hp > 0 && in_front(2.6f, 0.5f)) { act_stage = 1; d.pull_t = 0.25f; play(S_PULL); }
            else { act_stage = 9; play(S_SWING); show_hint("Missed! Get closer first"); }
        }
        if ((act_stage == 1 || act_stage == 2) && t >= 0.3f && t < 0.6f) { act_stage = 2; d.z = 0.9f; d.vz = 0; d.vx = d.vy = 0; }
        if (act_stage == 2 && t >= 0.6f)
        {
            act_stage = 3;
            d.z = 0.01f; d.vz = -8;
            hit_dummy(14, 0, 0, 0, 12, S_HEAVY, HEX(0xFF6070));
            spark(d.x, d.y, 0.05f, HEX(0xC8B890), 14, 2.5f);
            d.squash = 0.3f;
            shake = 9;
        }
        return true;
    case A_FIREARROW:
        if (act_stage == 0)
        {
            if (rnd(2)) spark(px + dirx * 0.6f, py + diry * 0.6f, 0.55f, rnd(2) ? HEX(0xFF8020) : HEX(0xFFD040), 1, 0.6f);
            if (t >= 0.9f)
            {
                act_stage = 1;
                new_orb(K_FIRE, px + dirx * 0.5f, py + diry * 0.5f, 0.5f, dirx * 11, diry * 11, 2.0f, 0.25f);
                play(S_FIRE);
                flash_t = 0.25f; flash_col = HEX(0xFF8020);
                show_banner("FIRE ARROW!", HEX(0xFF9030));
            }
        }
        return true;
    }
    return false;
}

static void use_move(int m)
{
    if (act != A_NONE) return;
    if (awk() && m == 3 && has_domain())
    {
        if (domain_used) { show_hint("Only one Domain per awakening"); play(S_FIZZLE); return; }
        domain_used = true;
        start_act(A_DOMAIN, 1.2f);
        play(S_DOMAIN);
        return;
    }
    if (cd[m] > 0)
    {
        char s[48];
        snprintf(s, sizeof(s), "%s: wait %d s", awk() ? full_awk[ch][m] : full_norm[ch][m], (int)ceilf(cd[m]));
        show_hint(s);
        play(S_FIZZLE);
        return;
    }
    cd[m] = awk() ? cd_awk[ch][m] : cd_norm[ch][m];
    if (ch != 0) { brawler_oni_move(m); return; }
    if (!awk())
    {
        if (m == 0) start_act(A_FLURRY, 1.0f);
        else if (m == 1) start_act(A_KICK, 0.7f);
        else if (m == 2) { start_act(A_PULL, 0.8f); play(S_PULL); }
        else { start_act(A_BURST, 0.5f); play(S_CHARGE); }
    }
    else
    {
        bool low = d.hp > 0 && d.hp <= LOW_HP;
        if (m == 0) { start_act(A_MAXBLUE, 0.8f); play(S_PULL); }
        else if (m == 1) { start_act(A_MAXRED, 0.7f); play(S_CHARGE); if (low) play(S_CRACKLE); }
        else { start_act(A_LANCE, 1.55f); play(S_LCHARGE); }
    }
}

static void punch(void)
{
    if (act != A_NONE || punch_lock > 0) return;
    if (m1_reset <= 0) m1 = 0;
    perfect_press = ch == 1 && awk() && focus_window(focus_phase());
    punch_hand = m1 & 1;
    start_act(A_PUNCH, m1 == 3 ? 0.34f : 0.2f);
    play(S_SWING);
}

// the red orb came back with the dummy: a perfect hit
static void star_strike(void)
{
    float nx = px + dirx * 0.9f, ny = py + diry * 0.9f;
    if (!solid(nx, ny)) { d.x = nx; d.y = ny; }
    d.z = 0.1f;
    hit_dummy(30, dirx * 13, diry * 13, 4, 16, S_CRIT, C_YELLOW);
    spark(d.x, d.y, 0.6f, HEX(0xFFD040), 20, 4.5f);
    spark(d.x, d.y, 0.6f, HEX(0x200810), 14, 3.5f);
    flash_t = 0.45f; flash_col = HEX(0xFFD040);
    shake = 12;
    show_banner("STAR STRIKE!", C_YELLOW);
    punch_hand = 1;
    start_act(A_STRIKE, 0.4f);
}

// ---------------------------------------------------------------- the special: blink (teleport) with a glass shatter

#define SHX 8
#define SHY 6
static float shard_vx[SHX * SHY], shard_vy[SHX * SHY];
static int crack_x[10], crack_y[10];

static orb_t *recallable(void)
{
    for (int i = 0; i < MAXO; i++)
        if (orbs[i].on && orbs[i].k == K_MAXRED && !orbs[i].back) return &orbs[i];
    return NULL;
}

static void special(void)
{
    orb_t *o = recallable();
    if (o)
    {
        o->back = true;
        o->life = 3;
        play(S_RECALL);
        show_hint("It's coming back! Catch the dummy with it");
        return;
    }
    if (act != A_NONE) return;
    if (spc_cd > 0)
    {
        char s[40];
        snprintf(s, sizeof(s), "%s: wait %d s", spc_name[ch], (int)ceilf(spc_cd));
        show_hint(s);
        play(S_FIZZLE);
        return;
    }
    spc_cd = SPC_CD;
    if (ch != 0) { start_act(A_LUNGE, 0.45f); play(S_DASH); return; }
    if (!shot) shot = heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
    if (shot)
    {
        memcpy(shot, lcd_framebuffer(), W * H * 2);
        shat_t = SHAT_LEN;
        for (int i = 0; i < SHX * SHY; i++)
        {
            float cx = (i % SHX + 0.5f) * (W / SHX) - W / 2, cy = (i / SHX + 0.5f) * (H / SHY) - H / 2;
            shard_vx[i] = cx * 3.2f + rnd(140) - 70;
            shard_vy[i] = cy * 3.2f + rnd(140) - 110;
        }
        for (int i = 0; i < 10; i++)
        {
            float a = i * 0.628f + rnd(30) / 100.0f;
            crack_x[i] = W / 2 + (int)(cosf(a) * 260);
            crack_y[i] = H / 2 + (int)(sinf(a) * 260);
        }
    }
    play(S_SHATTER);
    if (d.hp > 0 && in_front(16, 0.8f))
    {
        float dx = d.x - px, dy = d.y - py, dist = sqrtf(dx * dx + dy * dy);
        if (dist < 0.05f) dist = 0.05f;
        float ux = dx / dist, uy = dy / dist;
        float nx = d.x - ux * 1.0f, ny = d.y - uy * 1.0f;
        if (!solid(nx, ny)) { px = nx; py = ny; }
        pa = atan2f(uy, ux);
    }
    else
    {
        for (float s = 4; s > 0.3f; s -= 0.25f)
        {
            float nx = px + dirx * s, ny = py + diry * s;
            if (!solid(nx, ny) && !solid(nx + 0.25f, ny) && !solid(nx - 0.25f, ny) && !solid(nx, ny + 0.25f) && !solid(nx, ny - 0.25f))
            { px = nx; py = ny; break; }
        }
    }
    dirx = cosf(pa); diry = sinf(pa);
}

static void try_awaken(void)
{
    if (awk()) { show_hint("Already awakened!"); return; }
    if (act != A_NONE) return;
    if (meter >= 100)
    {
        start_act(A_AWAKEN, CUT_LEN);
        cut_chars = 0;
        play(S_HOLE);
    }
    else { play(S_FIZZLE); show_hint("Hit the dummy to fill your ult bar"); }
}

static void update_act(float dt)
{
    if (act == A_NONE) return;
    act_t += dt;
    float t = act_t;
    if (update_act_bo(dt)) { if (act_t >= act_len) act = A_NONE; return; }
    switch (act)
    {
    case A_PUNCH:
        if (act_stage == 0 && t >= (m1 == 3 ? 0.14f : 0.08f))
        {
            act_stage = 1;
            if (in_front(1.45f, 0.55f) && d.hp > 0)
            {
                if (ch == 1) { if (m1 == 3) bhit(6, 7, 2.5f, 9, S_HEAVY, C_ORANGE); else bhit(3, 0.6f, 0, 4, S_HIT, C_WHITE); }
                else if (m1 == 3) hit_dummy(6, dirx * 7, diry * 7, 2.5f, 9, S_HEAVY, C_ORANGE);
                else hit_dummy(3, dirx * 0.6f, diry * 0.6f, 0, 4, S_HIT, C_WHITE);
                if (ch == 2) add_mark();
            }
            m1 = (m1 + 1) % 4;
            m1_reset = 1.0f;
            if (m1 == 0) punch_lock = 0.55f;
        }
        break;
    case A_FLURRY:
    {
        int want = t < 0.85f ? (int)(t / 0.1f) : 9;
        while (act_stage < want && act_stage < 9)
        {
            act_stage++;
            punch_hand = act_stage & 1;
            if (act_stage < 9)
            {
                play(S_SWING);
                if (in_front(1.6f, 0.6f)) { if (ch == 1) { perfect_press = rnd(100) < 25; bhit(2, 0.25f, 0, 3, S_HIT, C_WHITE); } else hit_dummy(2, dirx * 0.25f, diry * 0.25f, 0, 3, S_HIT, C_WHITE); }
            }
            else if (in_front(1.7f, 0.6f)) hit_dummy(6, dirx * 8, diry * 8, 3, 10, S_HEAVY, C_ORANGE);
            else play(S_SWING);
        }
    } break;
    case A_KICK:
        if (act_stage == 0 && t >= 0.15f)
        {
            act_stage = 1;
            play(S_KICK);
            if (in_front(1.6f, 0.6f)) hit_dummy(5, dirx * 1.2f, diry * 1.2f, 0, 6, S_HIT, C_WHITE);
        }
        if (act_stage == 1 && t >= 0.45f)
        {
            act_stage = 2;
            play(S_KICK);
            if (in_front(1.8f, 0.6f)) hit_dummy(7, dirx * 6, diry * 6, 4, 10, S_HEAVY, C_ORANGE);
        }
        break;
    case A_PULL:
        if (act_stage == 0)
        {
            act_stage = 1;
            if (d.hp > 0 && in_front(9, 0.5f))
            {
                d.pull_t = 0.36f;
                orb_t *o = new_orb(K_BLUE, d.x, d.y, 0.55f, 0, 0, 0.45f, 0.22f);
                (void)o;
            }
            else
            {
                orb_t *o = new_orb(K_BLUE, px + dirx * 2.5f, py + diry * 2.5f, 0.5f, 0, 0, 0.45f, 0.2f);
                if (o) o->hit = true;
                show_hint("Missed! Look at the dummy first");
            }
        }
        if (act_stage == 1 && t >= 0.42f)
        {
            act_stage = 2;   // ...and kick it up
            play(S_KICK);
            if (d.hp > 0 && dummy_dist() < 2.0f && d.pull_t <= 0.05f)
                hit_dummy(8, dirx * 0.6f, diry * 0.6f, 7.5f, 9, S_HEAVY, C_BLUE);
        }
        break;
    case A_BURST:
        if (act_stage == 0 && t >= 0.3f)
        {
            act_stage = 1;
            new_orb(K_RED, px + dirx * 0.4f, py + diry * 0.4f, 0.45f, dirx * 12, diry * 12, 1.6f, 0.17f);
            play(S_DASH);
        }
        break;
    case A_MAXBLUE:
        if (act_stage == 0 && t >= 0.4f)
        {
            act_stage = 1;
            if (d.hp > 0 && d.hp <= LOW_HP)
            {
                orb_t *o = new_orb(K_MAXBLUE, px + dirx * 0.8f, py + diry * 0.8f, 0.6f, 0, 0, 10.5f, 0.42f);
                if (o) o->hold = 10;
                show_banner("GRAVITY WELL!", HEX(0x80B0FF));
            }
            else new_orb(K_MAXBLUE, px + dirx * 0.8f, py + diry * 0.8f, 0.6f, dirx * 3.2f, diry * 3.2f, 3.2f, 0.42f);
            shake = 4;
        }
        break;
    case A_MAXRED:
        if (act_stage == 0 && t >= 0.35f)
        {
            act_stage = 1;
            if (d.hp > 0 && d.hp <= LOW_HP)
            {
                orb_t *o = new_orb(K_NOVA, px + dirx * 0.5f, py + diry * 0.5f, 0.5f, dirx * 7, diry * 7, 2.5f, 0.32f);
                if (o) o->snd = 0.9f;
                show_hint("It's going nuclear...");
            }
            else
            {
                new_orb(K_MAXRED, px + dirx * 0.5f, py + diry * 0.5f, 0.45f, dirx * 15, diry * 15, 2.2f, 0.24f);
                play(S_MAXRED);
                show_hint("C = call it back!");
            }
            shake = 5;
        }
        break;
    case A_LANCE:
        if (act_stage == 0 && t >= 1.15f)
        {
            act_stage = 1;
            new_orb(K_PURPLE, px + dirx * 0.4f, py + diry * 0.4f, 0.45f, dirx * 6.5f, diry * 6.5f, 2.5f, 0.42f);
            play(S_LANCE);
            flash_t = 0.35f; flash_col = HEX(0xB050FF);
            shake = 8;
        }
        break;
    case A_AWAKEN:
    {
        int n = 0;
        if (t > 1.0f) n += (int)fminf((t - 1.0f) * 20, (float)strlen(cut_a[ch]));
        if (t > 2.2f) n += (int)fminf((t - 2.2f) * 24, (float)strlen(cut_b[ch]));
        if (n > cut_chars) { cut_chars = n; play(S_BLIP); }
        if (act_stage == 0 && t >= CUT_LEN - 0.05f)
        {
            act_stage = 1;
            awake_t = awake_len[ch];
            meter = 0;
            meter_dinged = false;
            domain_used = false;
            low_told = false;
            php = fminf(100, php + 25);
            for (int i = 0; i < 4; i++) cd[i] = 0;
            flash_t = 0.6f; flash_col = C_WHITE;
            shake = 8;
            play(S_AWAKEN);
            { char b2[32]; snprintf(b2, sizeof(b2), "%s!", ult_name[ch]); show_banner(b2, ult_col[ch]); }
            show_hint("New moves! Look at the bar");
        }
    } break;
    case A_DOMAIN:
        if (act_stage == 0 && t >= act_len - 0.05f)
        {
            act_stage = 1;
            domain_t = DOMAIN_LEN;
            flash_t = 0.4f; flash_col = HEX(0xD0B0FF);
            show_banner(ch == 2 ? "DOMAIN: BLADE TEMPLE" : "DOMAIN: STARFIELD", ch == 2 ? HEX(0xFF6070) : HEX(0xD8B8FF));
            show_hint("The dummy is stuck! Hit it!");
        }
        break;
    }
    if (act_t >= act_len) act = A_NONE;
}

// ---------------------------------------------------------------- update

static void reset_dummy(void)
{
    d = (dummy_t){8.0f, 6.0f, 0, 0, 0, 0, 0, 0, 0, 0, DHP, 1, 0, 0, 0, 0};
}

static void reset(void)
{
    px = 8.0f; py = 12.5f; pa = -PI_F / 2;
    reset_dummy();
    memset(orbs, 0, sizeof(orbs));
    memset(parts, 0, sizeof(parts));
    memset(cd, 0, sizeof(cd));
    act = A_NONE; m1 = 0; punch_lock = 0; m1_reset = 0;
    meter = 0; awake_t = 0; domain_t = 0; dash_t = 0; dash_cd = 0; spc_cd = 0; php = 100;
    domain_used = false; meter_dinged = false; low_told = false;
    combo = 0; combo_t = 0; flash_t = 0; banner_t = 0; hint_t = 0; shat_t = 0;
    shake = 0;
    memset(mark_t, 0, sizeof(mark_t));
    dom_tick = 0; perfect_press = false; focus_last = 0;
}

static void move_player(float mx, float my)
{
    const float R = 0.22f;
    float nx = px + mx;
    if (!solid(nx + (mx > 0 ? R : -R), py - R * 0.7f) && !solid(nx + (mx > 0 ? R : -R), py + R * 0.7f)) px = nx;
    float ny = py + my;
    if (!solid(px - R * 0.7f, ny + (my > 0 ? R : -R)) && !solid(px + R * 0.7f, ny + (my > 0 ? R : -R))) py = ny;
    float dx = px - d.x, dy = py - d.y, dist = sqrtf(dx * dx + dy * dy);
    if (dist < 0.45f && dist > 0.001f && d.z < 0.6f)
    {
        float nx2 = d.x + dx / dist * 0.45f, ny2 = d.y + dy / dist * 0.45f;
        if (!solid(nx2, ny2)) { px = nx2; py = ny2; }
    }
}

static void update_dummy(float dt)
{
    if (d.burn > 0 && d.hp > 0)
    {
        d.burn -= dt;
        d.burn_tick -= dt;
        if (rnd(2)) spark(d.x, d.y, 0.3f + rnd(60) / 100.0f, rnd(2) ? HEX(0xFF8020) : HEX(0xFFD040), 1, 0.8f);
        if (d.burn_tick <= 0) { d.burn_tick = 0.4f; hit_dummy(2, 0, 0, 0, 2, S_FIZZLE, HEX(0xFF8020)); }
    }
    if (d.pull_t > 0)
    {
        float tx = px + dirx * 1.1f, ty = py + diry * 1.1f;
        float dx = tx - d.x, dy = ty - d.y, dist = sqrtf(dx * dx + dy * dy);
        float sp = fmaxf(dist / fmaxf(d.pull_t, 0.05f), 3);
        if (dist > 0.05f) { d.vx = dx / dist * sp; d.vy = dy / dist * sp; }
        d.z = fminf(d.z + dt * 1.2f, 0.25f);
        d.pull_t -= dt;
        if (d.pull_t <= 0) { d.vx *= 0.1f; d.vy *= 0.1f; d.vz = 0; }
    }
    if (domain_t > 0) { d.vx = d.vy = 0; d.vz = 0; d.z += (0.18f - d.z) * dt * 3; }

    const float R = 0.25f;
    float nx = d.x + d.vx * dt;
    if (solid(nx + (d.vx > 0 ? R : -R), d.y))
    {
        if (fabsf(d.vx) > 4.5f && d.hp > 0) { hit_dummy(4, 0, 0, 0, 6, S_SLAM, C_RED); spark(d.x + (d.vx > 0 ? R : -R), d.y, 0.4f, HEX(0x9A9AA6), 10, 2); shake = fmaxf(shake, 5); }
        d.vx = -d.vx * 0.3f;
    }
    else d.x = nx;
    float ny = d.y + d.vy * dt;
    if (solid(d.x, ny + (d.vy > 0 ? R : -R)))
    {
        if (fabsf(d.vy) > 4.5f && d.hp > 0) { hit_dummy(4, 0, 0, 0, 6, S_SLAM, C_RED); spark(d.x, d.y + (d.vy > 0 ? R : -R), 0.4f, HEX(0x9A9AA6), 10, 2); shake = fmaxf(shake, 5); }
        d.vy = -d.vy * 0.3f;
    }
    else d.y = ny;

    if (d.z > 0 && d.pull_t <= 0 && domain_t <= 0)
    {
        d.z += d.vz * dt;
        d.vz -= 16 * dt;
        if (d.z <= 0)
        {
            d.z = 0;
            if (d.vz < -5) { play(S_SLAM); spark(d.x, d.y, 0.05f, HEX(0xB8A880), 8, 1.5f); d.squash = 0.2f; }
            d.vz = 0;
        }
    }
    if (d.z <= 0.001f && d.pull_t <= 0)
    {
        float f = expf(-5.5f * dt);
        d.vx *= f; d.vy *= f;
    }

    // the wobble: a spring pulls it back up straight
    if (d.hp > 0)
        d.tv += (-130 * d.tilt - 7.5f * d.tv) * dt;
    else
    {
        float target = d.side > 0 ? 1.45f : -1.45f;
        d.tv += (-60 * (d.tilt - target) - 9 * d.tv) * dt;
        d.respawn -= dt;
        if (d.respawn <= 0)
        {
            reset_dummy();
            if (dummy_dist() < 1.5f) d.y = 10.0f;
            for (int i = 0; i < MAXO; i++) if (orbs[i].k == K_MAXBLUE) orbs[i].on = false;
            play(S_DING);
            spark(d.x, d.y, 0.5f, C_ACCENT, 18, 2);
            show_hint("New dummy!");
            low_told = false;
        }
    }
    d.tilt += d.tv * dt;
    if (d.tilt > 1.6f) d.tilt = 1.6f;
    if (d.tilt < -1.6f) d.tilt = -1.6f;
    if (d.flash > 0) d.flash -= dt;
    if (d.squash > 0) d.squash -= dt;
}

static void update_orb(orb_t *o, float dt)
{
    o->life -= dt;
    if (o->k == K_BLUE)
    {
        if (!o->hit && d.pull_t > 0) { o->x = d.x; o->y = d.y; o->z = 0.55f + d.z; }
        if (rnd(3) == 0) spark(o->x, o->y, o->z, C_BLUE, 1, 1.2f);
        if (o->life <= 0) o->on = false;
        return;
    }
    if (o->k == K_MAXBLUE)
    {
        if (o->hold > 0)
        {
            // low HP: go to the dummy, then stay there for 10 seconds
            if (!o->back)
            {
                float dx = d.x - o->x, dy = d.y - o->y, dist = sqrtf(dx * dx + dy * dy);
                float stepd = 6 * dt;
                if (dist <= stepd || d.hp <= 0) o->back = true;
                else { o->x += dx / dist * stepd; o->y += dy / dist * stepd; }
            }
            o->hold -= dt;
            if (o->hold <= 0) o->life = 0;
        }
        else
        {
            float nx = o->x + o->vx * dt, ny = o->y + o->vy * dt;
            if (solid(nx, ny)) { o->vx = o->vy = 0; }
            else { o->x = nx; o->y = ny; }
        }
        // suck the dummy in
        float dx = o->x - d.x, dy = o->y - d.y, dist = sqrtf(dx * dx + dy * dy);
        if (d.hp > 0 && domain_t <= 0 && dist < 4.5f)
        {
            if (dist > 0.05f)
            {
                float f = 34.0f / (dist + 0.5f);
                d.vx += dx / dist * f * dt; d.vy += dy / dist * f * dt;
            }
            float sp = sqrtf(d.vx * d.vx + d.vy * d.vy), lim = fmaxf(1.0f, dist * 4);
            if (sp > lim) { d.vx *= lim / sp; d.vy *= lim / sp; }
            if (dist < 1.6f) { d.z += (fmaxf(0, o->z - 0.55f) - d.z) * fminf(1, dt * 4); d.vz = 0; if (d.z < 0.01f) d.z = 0.01f; }
            if (dist < 1.0f)
            {
                o->tick -= dt;
                if (o->tick <= 0) { o->tick = 0.25f; hit_dummy(2, 0, 0, 0, 3, S_HIT, HEX(0x80A8FF)); }
            }
        }
        for (int k = 0; k < 2; k++) spiral(o->x, o->y, o->z, rnd(3) ? HEX(0x4070FF) : HEX(0xC8D8FF));
        o->snd -= dt;
        if (o->snd <= 0) { play(S_HOLE); o->snd = 2.9f; }
        if (o->life <= 0)
        {
            spark(o->x, o->y, o->z, HEX(0x80A8FF), 24, 3.5f);
            play(S_BOOM);
            o->on = false;
        }
        return;
    }
    if (o->k == K_MAXRED && o->back)
    {
        float dx = px - o->x, dy = py - o->y, dist = sqrtf(dx * dx + dy * dy);
        if (dist < 0.05f) dist = 0.05f;
        o->vx = dx / dist * 13; o->vy = dy / dist * 13;
        o->x += o->vx * dt; o->y += o->vy * dt;
        if (rnd(2)) spark(o->x, o->y, o->z, HEX(0xFF5040), 1, 0.8f);
        if (!o->carry && d.hp > 0)
        {
            float ex = d.x - o->x, ey = d.y - o->y;
            if (ex * ex + ey * ey < 0.36f && d.z < 1.2f) { o->carry = true; play(S_HIT); d.pull_t = 0; }
        }
        if (o->carry)
        {
            if (d.hp <= 0) o->carry = false;
            else { d.x = o->x; d.y = o->y; d.vx = d.vy = 0; d.vz = 0; d.z = 0.15f; }
        }
        if (dist < 0.9f)
        {
            if (o->carry) star_strike();
            else
            {
                spark(px + dirx * 0.4f, py + diry * 0.4f, 0.4f, HEX(0xFF6040), 18, 3);
                hurt_player(15);
                show_hint("Ouch! Your own orb hit you");
            }
            o->on = false;
        }
        else if (o->life <= 0) { spark(o->x, o->y, o->z, HEX(0xFF6040), 10, 2); o->on = false; }
        return;
    }
    if (o->k == K_SLASH || o->k == K_FIRE)
    {
        o->x += o->vx * dt; o->y += o->vy * dt;
        if (o->k == K_FIRE) spark(o->x, o->y, o->z, rnd(2) ? HEX(0xFF8020) : HEX(0xFFD040), 2, 1.2f);
        float dx = d.x - o->x, dy = d.y - o->y;
        bool touch = d.hp > 0 && dx * dx + dy * dy < 0.3f && fabsf(d.z + 0.45f - o->z) < 0.9f;
        if (touch && o->k == K_SLASH)
        {
            float sp = sqrtf(o->vx * o->vx + o->vy * o->vy);
            hit_dummy(awk() ? 9 : 7, o->vx / sp * 2, o->vy / sp * 2, 0, 10, S_SLASH, C_WHITE);
            add_mark();
            o->on = false;
            return;
        }
        if (touch || solid(o->x, o->y) || o->life <= 0)
        {
            float bx = o->x - o->vx * 0.03f, by = o->y - o->vy * 0.03f;
            if (o->k == K_FIRE)
            {
                explode(bx, by, o->z, 2.2f, 24, S_BOOM, HEX(0xFF8020), 30);
                spark(bx, by, o->z, HEX(0xFFD040), 16, 3);
                float ex = d.x - bx, ey = d.y - by;
                if (ex * ex + ey * ey < 2.2f * 2.2f && d.hp > 0) { d.burn = 4; d.burn_tick = 0.4f; }
                flash_t = 0.3f; flash_col = HEX(0xFF8020);
                play(S_FIRE);
            }
            else spark(bx, by, o->z, C_WHITE, 6, 1.5f);
            o->on = false;
        }
        return;
    }
    // flying orbs: red, MAX red, supernova, star lance
    o->x += o->vx * dt;
    o->y += o->vy * dt;
    if (o->k == K_PURPLE) { spark(o->x, o->y, o->z, HEX(0xC080FF), 2, 1.5f); if (rnd(2)) spark(o->x, o->y, o->z, HEX(0x6040FF), 1, 1); }
    else if (o->k == K_NOVA)
    {
        spark(o->x, o->y, o->z, rnd(2) ? C_WHITE : HEX(0xFF4020), 2, 2.5f);
        o->snd -= dt;
        if (o->snd <= 0) { play(S_CRACKLE); o->snd = 0.95f; }
    }
    else if (o->k == K_MAXRED) spark(o->x, o->y, o->z, rnd(2) ? HEX(0xFF3020) : HEX(0xFFA080), 1, 1.0f);
    else if (rnd(2)) spark(o->x, o->y, o->z, HEX(0xFF5040), 1, 0.8f);

    float dx = d.x - o->x, dy = d.y - o->y;
    float reach = o->k == K_PURPLE ? 0.75f : o->k == K_NOVA ? 0.6f : 0.45f;
    if (!o->hit && d.hp > 0 && dx * dx + dy * dy < reach * reach && fabsf(d.z + 0.45f - o->z) < 0.9f)
    {
        if (o->k == K_RED) { explode(o->x, o->y, o->z, 1.3f, 12, S_BOOM, HEX(0xFF6050), 18); o->on = false; return; }
        if (o->k == K_MAXRED) { explode(o->x, o->y, o->z, 1.9f, 20, S_BOOM, HEX(0xFF4030), 26); o->on = false; return; }
        if (o->k == K_NOVA) { nova_boom(o->x, o->y, o->z); o->on = false; return; }
        float sp = sqrtf(o->vx * o->vx + o->vy * o->vy);
        o->hit = true;
        hit_dummy(30, o->vx / sp * 12, o->vy / sp * 12, 4, 14, S_BOOM, HEX(0xD090FF));
        spark(o->x, o->y, o->z, HEX(0xE0B0FF), 26, 4);
        shake = 10;
    }
    if (solid(o->x, o->y) || o->life <= 0)
    {
        float bx = o->x - o->vx * 0.03f, by = o->y - o->vy * 0.03f;
        bool air = o->life <= 0;
        if (o->k == K_RED) { if (air) spark(bx, by, o->z, HEX(0xFF8040), 10, 2); else explode(bx, by, o->z, 1.3f, 12, S_SLAM, HEX(0xFF8040), 14); }
        else if (o->k == K_MAXRED) { if (air) spark(bx, by, o->z, HEX(0xFF8040), 12, 2); else explode(bx, by, o->z, 1.9f, 20, S_BOOM, HEX(0xFF4030), 22); }
        else if (o->k == K_NOVA) nova_boom(bx, by, o->z);
        else { spark(bx, by, o->z, HEX(0xC080FF), 30, 3); if (!air) { play(S_BOOM); shake = fmaxf(shake, 8); } }
        o->on = false;
    }
}

static void update_world(float dt)
{
    for (int i = 0; i < MAXO; i++)
        if (orbs[i].on) update_orb(&orbs[i], dt);
    for (int i = 0; i < MAXP; i++)
    {
        part_t *p = &parts[i];
        if (p->life <= 0) continue;
        p->life -= dt;
        p->x += p->vx * dt; p->y += p->vy * dt; p->z += p->vz * dt;
        p->vz -= 5 * dt;
        if (p->z < 0) { p->z = 0; p->vz = -p->vz * 0.4f; p->vx *= 0.6f; p->vy *= 0.6f; }
    }
}

// ---------------------------------------------------------------- drawing the 3D world

static void render_floor(uint16_t *fb)
{
    float rdx0 = dirx - plx, rdy0 = diry - ply, rdx1 = dirx + plx, rdy1 = diry + ply;
    bool dom = domain_t > 0 && ch == 0;
    for (int y = 0; y < H; y++)
    {
        uint16_t *row = fb + y * W;
        int p = y - hz;
        if (p == 0) { for (int x = 0; x < W; x++) row[x] = 0; continue; }
        bool floor = p > 0;
        float rowd = 0.5f * H / (float)(p > 0 ? p : -p);
        float f = 1.0f - 0.09f * rowd;
        if (f < 0.2f) f = 0.2f;
        uint16_t ca, cb, cl;
        if (dom)
        {
            float g = 1.0f - 0.06f * rowd;
            if (g < 0.1f) g = 0.1f;
            ca = cb = floor ? rgb(8, 5, 18) : rgb(4, 3, 12);
            cl = floor ? rgb((int)(150 * g), (int)(80 * g), (int)(240 * g)) : rgb(4, 3, 12);
        }
        else if (floor)
        {
            ca = rgb((int)(156 * f), (int)(146 * f), (int)(90 * f));        // tatami mats
            cb = rgb((int)(142 * f), (int)(134 * f), (int)(82 * f));
            cl = rgb((int)(62 * f), (int)(76 * f), (int)(44 * f));
        }
        else
        {
            ca = cb = rgb((int)(60 * f), (int)(42 * f), (int)(30 * f));      // wooden ceiling
            cl = rgb((int)(34 * f), (int)(22 * f), (int)(15 * f));
        }
        float sx = (rdx1 - rdx0) * rowd / W, sy = (rdy1 - rdy0) * rowd / W;
        float fx = px + rowd * rdx0 + 64, fy = py + rowd * rdy0 + 64;
        if (dom && !floor)
        {
            for (int x = 0; x < W; x++)
            {
                uint32_t hv = hsh((uint32_t)(int)(fx * 6) * 7919u + (uint32_t)(int)(fy * 6) * 104729u);
                row[x] = hv % 41 == 0 ? (hv & 64 ? C_WHITE : HEX(0xB8A0FF)) : ca;
                fx += sx; fy += sy;
            }
            continue;
        }
        float lw = dom ? 0.035f : 0.05f;
        for (int x = 0; x < W; x++)
        {
            int ix = (int)fx, iy = (int)fy;
            float frx = fx - ix, fry = fy - iy;
            uint16_t c;
            if (floor)
            {
                if (frx < lw || fry < lw) c = cl;
                else c = ((ix + iy) & 1) ? ca : cb;
            }
            else c = (frx < 0.12f) ? cl : ca;
            row[x] = c;
            fx += sx; fy += sy;
        }
    }
}

static void render_walls(uint16_t *fb)
{
    bool dom = domain_t > 0 && ch == 0;
    for (int x = 0; x < W; x++)
    {
        float cam = 2.0f * x / W - 1;
        float rdx = dirx + plx * cam, rdy = diry + ply * cam;
        int mx = (int)px, my = (int)py;
        float ddx = rdx == 0 ? 1e30f : fabsf(1 / rdx), ddy = rdy == 0 ? 1e30f : fabsf(1 / rdy);
        int sx, sy;
        float sdx, sdy;
        if (rdx < 0) { sx = -1; sdx = (px - mx) * ddx; } else { sx = 1; sdx = (mx + 1.0f - px) * ddx; }
        if (rdy < 0) { sy = -1; sdy = (py - my) * ddy; } else { sy = 1; sdy = (my + 1.0f - py) * ddy; }
        int side = 0, t = 0;
        for (int i = 0; i < 64; i++)
        {
            if (sdx < sdy) { sdx += ddx; mx += sx; side = 0; }
            else { sdy += ddy; my += sy; side = 1; }
            t = cell(mx, my);
            if (t) break;
        }
        if (!t) t = 1;
        float pd = side == 0 ? sdx - ddx : sdy - ddy;
        if (pd < 0.05f) pd = 0.05f;
        zbuf[x] = pd;
        int lh = (int)(H / pd);
        int y0 = hz - lh / 2, y1 = y0 + lh;
        float wx = side == 0 ? py + pd * rdy : px + pd * rdx;
        wx -= floorf(wx);
        int tx = (int)(wx * TS);
        if (tx > TS - 1) tx = TS - 1;
        if ((side == 0 && rdx > 0) || (side == 1 && rdy < 0)) tx = TS - 1 - tx;
        int lvl = (int)(pd * 0.85f) + side;
        if (lvl > NL - 1) lvl = NL - 1;
        int ti = t - 1;
        if (dom) { ti = 4; lvl = side; }
        const uint16_t *tp = tex + (ti * NL + lvl) * TS * TS + tx;
        int ya = y0 < 0 ? 0 : y0, yb = y1 > H ? H : y1;
        uint32_t step = (uint32_t)((TS << 16) / (lh > 0 ? lh : 1));
        uint32_t pos = (uint32_t)(ya - y0) * step;
        uint16_t *p = fb + ya * W + x;
        for (int y = ya; y < yb; y++)
        {
            *p = tp[((pos >> 16) & (TS - 1)) * TS];
            pos += step;
            p += W;
        }
    }
}

static bool project(float wx, float wy, float wz, float *sx, float *sy, float *depth, float *scale)
{
    float dx = wx - px, dy = wy - py;
    float ty = dirx * dx + diry * dy;
    if (ty < 0.15f) return false;
    float tx = (dirx * dy - diry * dx) / FOVK;
    *sx = W / 2 * (1 + tx / ty);
    *scale = H / ty;
    *sy = hz + (0.5f - wz) * H / ty;
    *depth = ty;
    return true;
}

// The dummy is drawn into a small picture first (so it can tilt), then stretched into the world.
#define DW 56
#define DH 66
#define TRANSP 0x0120
static EXT_RAM_BSS_ATTR uint16_t dcan[DW * DH];

static void dummy_canvas(void)
{
    float ct = cosf(d.tilt), st = sinf(d.tilt);
    float sq = 1.0f - (d.squash > 0 ? d.squash : 0) * 0.6f;
    bool fl = d.flash > 0;
    uint16_t c_post = HEX(0x6B4A2E), c_postd = HEX(0x4A321E);
    uint16_t c_body = fl ? HEX(0xFFF4E8) : HEX(0xD8B07A), c_bodyd = fl ? HEX(0xFFE0D0) : HEX(0xB08A58);
    uint16_t c_rope = HEX(0x8A6A3A), c_red = fl ? C_WHITE : HEX(0xD83A3A), c_wht = HEX(0xF4EEE0);
    uint16_t c_stand = HEX(0x3E2A1A), c_standl = HEX(0x5A3E28), c_eye = HEX(0x3A2010);
    for (int v = 0; v < DH; v++)
        for (int u = 0; u < DW; u++)
        {
            float x = u - DW / 2 + 0.5f, y = v - (DH - 6) + 0.5f;    // pivot near the bottom
            uint16_t c = TRANSP;
            // the stand (doesn't tilt)
            if (y >= -1 && y <= 5 && fabsf(x) <= 13 - (y + 1) * 0.6f) c = y < 1.5f ? c_standl : c_stand;
            // turn the point into the dummy's own (tilted) space
            float lx = ct * x + st * y, ly = (-st * x + ct * y) / sq;
            if (ly < 0)
            {
                if (fabsf(lx) <= 2.2f && ly >= -27) c = lx > 0.8f ? c_postd : c_post;                // post
                if (ly >= -46 && ly <= -41 && fabsf(lx) <= 19)                                         // arms
                    c = fabsf(lx) > 16 ? c_rope : (ly > -42.5f ? c_bodyd : c_body);
                float bx = lx / 11.5f, by = (ly + 33) / 14.5f;                                         // body
                if (bx * bx + by * by <= 1)
                {
                    c = (bx > 0.55f) ? c_bodyd : c_body;
                    if (fabsf(ly + 23) < 1.3f) c = c_rope;                                            // belt
                    float tr = sqrtf(lx * lx + (ly + 35) * (ly + 35));                                // target
                    if (tr < 6.5f) c = tr < 2.2f ? c_red : tr < 4.4f ? c_wht : c_red;
                }
                float hr = sqrtf(lx * lx + (ly + 54) * (ly + 54));                                   // head
                if (hr <= 8.5f)
                {
                    c = lx > 4.5f ? c_bodyd : c_body;
                    // X eyes and a stitched mouth
                    for (int e = -1; e <= 1; e += 2)
                    {
                        float ex = lx - e * 3.3f, ey = ly + 56;
                        if (fabsf(ex) < 1.8f && fabsf(ey) < 1.8f && fabsf(fabsf(ex) - fabsf(ey)) < 0.7f) c = c_eye;
                    }
                    if (fabsf(ly + 50) < 0.7f && fabsf(lx) < 3.5f && ((int)(lx + 10) & 1)) c = c_eye;
                }
            }
            dcan[v * DW + u] = c;
        }
}

static void draw_dummy(uint16_t *fb)
{
    float sx, sy, dep, sc;
    // shadow on the floor
    if (project(d.x, d.y, 0, &sx, &sy, &dep, &sc))
    {
        int rw = (int)(0.32f * sc), rh = (int)(0.07f * sc) + 1;
        float shrink = 1.0f / (1 + d.z * 1.5f);
        rw = (int)(rw * shrink);
        for (int yy = -rh; yy <= rh; yy++)
        {
            int y = (int)sy + yy;
            if (y < 0 || y >= H) continue;
            float k = 1 - (float)(yy * yy) / (rh * rh + 1);
            int hw = (int)(rw * sqrtf(k > 0 ? k : 0));
            for (int x = (int)sx - hw; x <= (int)sx + hw; x++)
                if (x >= 0 && x < W && zbuf[x] > dep) fb[y * W + x] = blend(fb[y * W + x], 0, 110);
        }
    }
    if (!project(d.x, d.y, d.z, &sx, &sy, &dep, &sc)) return;
    dummy_canvas();
    float wpx = 0.84f * sc, hpx = 0.99f * sc;           // world size: 0.84 wide, 0.99 tall
    int left = (int)(sx - wpx / 2), top = (int)(sy - hpx);
    int iw = (int)wpx, ih = (int)hpx;
    dsx = (int)sx; dsy = top; dsh = ih;
    if (iw < 1 || ih < 1) return;
    int xa = left < 0 ? 0 : left, xb = left + iw > W ? W : left + iw;
    int ya = top < 0 ? 0 : top, yb = top + ih > H ? H : top + ih;
    for (int x = xa; x < xb; x++)
    {
        if (zbuf[x] <= dep) continue;
        int u = (x - left) * DW / iw;
        for (int y = ya; y < yb; y++)
        {
            int v = (y - top) * DH / ih;
            uint16_t c = dcan[v * DW + u];
            if (c != TRANSP) fb[y * W + x] = c;
        }
    }
    // health bar above it
    int bx = (int)sx, by = top - 10;
    if (by < 2) by = 2;
    if (bx > 20 && bx < W - 20 && zbuf[bx] > dep)
    {
        int bw = 60;
        gfx_rect(bx - bw / 2 - 1, by - 1, bw + 2, 7, HEX(0x101010));
        int fw = bw * d.hp / DHP;
        gfx_rect(bx - bw / 2, by, fw, 5, d.hp > DHP / 2 ? C_GREEN : d.hp > LOW_HP ? C_ORANGE : C_RED);
        if (dep < 4.5f) gfx_text_center(bx, by - 15, "Dummy", F_BOLD_S, C_WHITE);
    }
}

static void draw_ball(uint16_t *fb, float wx, float wy, float wz, float r, uint16_t mid, uint16_t core, uint16_t glow)
{
    float sx, sy, dep, sc;
    if (!project(wx, wy, wz, &sx, &sy, &dep, &sc)) return;
    int R = (int)(r * sc);
    if (R < 1) R = 1;
    if (R > 90) R = 90;
    int Rg = R * 3 / 2 + 2;
    int cx = (int)sx, cy = (int)sy;
    for (int yy = -Rg; yy <= Rg; yy++)
    {
        int y = cy + yy;
        if (y < 0 || y >= H) continue;
        for (int xx = -Rg; xx <= Rg; xx++)
        {
            int x = cx + xx;
            if (x < 0 || x >= W || zbuf[x] < dep) continue;
            int dd = xx * xx + yy * yy;
            uint16_t *p = &fb[y * W + x];
            if (dd <= R * R / 4) *p = mid;
            else if (dd <= R * R) *p = core;
            else if (dd <= Rg * Rg) *p = blend(*p, glow, 150 - 120 * (dd - R * R) / (Rg * Rg - R * R + 1));
        }
    }
}

typedef struct { float depth; int kind, idx; } spr_t;

static void render_sprites(uint16_t *fb)
{
    dsx = -1;
    spr_t list[MAXO + 1];
    int n = 0;
    list[n++] = (spr_t){(d.x - px) * dirx + (d.y - py) * diry, 0, 0};
    for (int i = 0; i < MAXO; i++)
        if (orbs[i].on) list[n++] = (spr_t){(orbs[i].x - px) * dirx + (orbs[i].y - py) * diry, 1, i};
    for (int i = 1; i < n; i++)   // far first
        for (int j = i; j > 0 && list[j].depth > list[j - 1].depth; j--) { spr_t t = list[j]; list[j] = list[j - 1]; list[j - 1] = t; }
    float pulse = 1 + 0.12f * sinf(millis() / 40.0f);
    for (int i = 0; i < n; i++)
    {
        if (list[i].kind == 0) { draw_dummy(fb); continue; }
        orb_t *o = &orbs[list[i].idx];
        switch (o->k)
        {
        case K_BLUE: draw_ball(fb, o->x, o->y, o->z, o->r * pulse, C_WHITE, HEX(0x60B0FF), HEX(0x2060FF)); break;
        case K_RED: draw_ball(fb, o->x, o->y, o->z, o->r * pulse, C_WHITE, HEX(0xFF5040), HEX(0xFF2010)); break;
        case K_PURPLE: draw_ball(fb, o->x, o->y, o->z, o->r * pulse, C_WHITE, HEX(0xB060FF), HEX(0x7020E0)); break;
        case K_MAXBLUE: draw_ball(fb, o->x, o->y, o->z, o->r * (1 + 0.08f * sinf(millis() / 25.0f)), HEX(0x020108), HEX(0x2848D8), HEX(0x4080FF)); break;
        case K_MAXRED: draw_ball(fb, o->x, o->y, o->z, o->r * pulse, C_WHITE, HEX(0xFF3020), HEX(0xFF1000)); break;
        case K_SLASH: draw_slash(fb, o); break;
        case K_FIRE: draw_ball(fb, o->x, o->y, o->z, o->r * (0.9f + rnd(30) / 100.0f), HEX(0xFFF0A0), HEX(0xFF9020), HEX(0xFF4000)); break;
        case K_NOVA: draw_ball(fb, o->x, o->y, o->z, o->r * (0.85f + rnd(40) / 100.0f), C_WHITE, HEX(0xFFC090), HEX(0xFF2000)); break;
        }
    }
    for (int i = 0; i < MAXP; i++)
    {
        part_t *p = &parts[i];
        if (p->life <= 0) continue;
        float sx, sy, dep, sc;
        if (!project(p->x, p->y, p->z, &sx, &sy, &dep, &sc)) continue;
        int s = (int)(0.045f * sc);
        if (s < 1) s = 1;
        if (s > 6) s = 6;
        int x0 = (int)sx, y0 = (int)sy;
        for (int y = y0; y < y0 + s; y++)
            for (int x = x0; x < x0 + s; x++)
                if (x >= 0 && x < W && y >= 0 && y < H && zbuf[x] > dep) fb[y * W + x] = p->c;
    }
}

// ---------------------------------------------------------------- first-person hands and HUD

static void dim_rect(uint16_t *fb, int x, int y, int w, int h, uint16_t col, int al)
{
    for (int yy = y; yy < y + h; yy++)
    {
        if (yy < 0 || yy >= H) continue;
        for (int xx = x; xx < x + w; xx++)
            if (xx >= 0 && xx < W) fb[yy * W + xx] = blend(fb[yy * W + xx], col, al);
    }
}

static void fist(int cx, int cy, int s, bool left, uint16_t glow)
{
    static const uint32_t sk[NCH] = {0xF0C8A0, 0xE8B890, 0xE8B0A0}, skd[NCH] = {0xC89A74, 0xB88A68, 0xB07060};
    static const uint32_t slv[NCH] = {0x1A1C2E, 0x1C2840, 0xE8E2D4}, cf[NCH] = {0x2E3250, 0xB02828, 0xC8C0B0};
    uint16_t skin = HEX(sk[ch]), skind = HEX(skd[ch]), sleeve = HEX(slv[ch]), cuff = HEX(cf[ch]);
    if (glow) gfx_round_rect(cx - s / 2 - 4, cy - s / 2 - 4, s + 8, s * 85 / 100 + 8, s / 4 + 4, glow);
    gfx_rect(cx - s * 45 / 100, cy + s * 30 / 100, s * 90 / 100, H, sleeve);
    gfx_rect(cx - s * 45 / 100, cy + s * 30 / 100, s * 90 / 100, s / 6, cuff);
    gfx_round_rect(cx - s / 2, cy - s / 2, s, s * 85 / 100, s / 4, skin);
    for (int i = 0; i < 3; i++) gfx_rect(cx - s / 2 + s / 4 + i * s / 4 - 1, cy - s / 2 + 3, 2, s / 3, skind);
    int thx = left ? cx + s / 6 : cx - s / 2 - s / 8;
    gfx_round_rect(thx, cy - s / 10, s / 3 + s / 8, s / 4, s / 8, skind);
    if (ch == 1) gfx_rect(cx - s / 2 + 2, cy + s / 5, s - 4, s / 7, HEX(0xF2F0EA));          // hand tape
    if (ch == 2)
    {
        gfx_rect(cx - s / 2 + 4, cy + s / 8, s - 8, 2, HEX(0x101010));                         // marks
        gfx_rect(cx - s / 2 + 6, cy + s / 4, s - 12, 2, HEX(0x101010));
        for (int i = 0; i < 3; i++)                                                            // claws
        {
            int kx = cx - s / 2 + s / 4 + i * s / 4;
            gfx_triangle(kx - 3, cy - s / 2 + 1, kx + 3, cy - s / 2 + 1, kx, cy - s / 2 - 6, HEX(0xF4EEE6));
        }
    }
}

static void bar(int x, int y, int w, int h, float frac, uint16_t col)
{
    gfx_rect(x - 1, y - 1, w + 2, h + 2, HEX(0x05070C));
    gfx_rect(x, y, w, h, HEX(0x24283A));
    int f = (int)(w * (frac < 0 ? 0 : frac > 1 ? 1 : frac));
    gfx_rect(x, y, f, h, col);
}

static void foot(int cx, int cy, int s)
{
    uint16_t pants = HEX(0x1A1C2E), shoe = HEX(0x2C2C34), sole = HEX(0xE8E8E8);
    gfx_rect(cx - s * 35 / 100, cy + s / 3, s * 70 / 100, H, pants);
    gfx_round_rect(cx - s / 2, cy - s / 3, s, s * 2 / 3 + 4, s / 3, shoe);
    gfx_rect(cx - s / 2 + 4, cy - s / 3 + 3, s - 8, s / 9 + 1, sole);
}

static void hand_orb(int x, int y, int r, uint16_t outer, uint16_t inner, uint16_t mid)
{
    gfx_circle(x, y, r + 5, outer);
    gfx_circle(x, y, r, inner);
    gfx_circle(x, y, r / 2, mid);
}

// hands for the Brawler and Oni moves (true = drawn)
static bool hands_extra(int lx, int ly, int rx, int ry, uint16_t glow)
{
    float t = act_t;
    int ls = 44, rs = 44;
    float ph = -1;
    int hand = 1, tx = 170, ty = 150;
    bool swipe = false;
    switch (act)
    {
    case A_DFIST: ph = t / 0.3f; break;
    case A_PCOMBO: ph = fmodf(t, 0.333f) / 0.333f; hand = (int)(t / 0.333f) & 1; glow = HEX(0xFF3050); break;
    case A_LUNGE: ph = t / act_len; swipe = ch == 2; break;
    case A_REND: ph = t / act_len; swipe = true; if (awk()) glow = HEX(0xFF3048); break;
    case A_SLASH: ph = t / act_len; hand = 0; swipe = true; break;
    case A_CLAWS: ph = fmodf(t, 0.11f) / 0.11f; hand = (int)(t / 0.11f) & 1; swipe = true; break;
    case A_STORM: ph = fmodf(t, 0.12f) / 0.12f; hand = (int)(t / 0.12f) & 1; swipe = true; glow = HEX(0xFF4050); break;
    case A_FINAL:
        if (t < 1.1f)
        {
            int j = rnd(3) - 1;
            uint16_t g = (millis() / 80) % 2 ? HEX(0xFF3050) : HEX(0x400010);
            fist(lx + 20 + j, ly + 18, ls, true, g);
            fist(rx - 20 + j, ry + 18, rs, false, g);
            return true;
        }
        ph = (t - 1.1f) / 0.4f; glow = HEX(0xFF3050); ty = 130;
        break;
    case A_RUSH:
        if (t < 0.35f) { fist(lx + 20, ly + 10, ls, true, glow); fist(rx - 20, ry + 10, rs, false, glow); return true; }
        ph = (t - 0.35f) / 0.25f; ty = 110;
        break;
    case A_SKICK:
    {
        float k = sinf(PI_F * fminf(1, t / 0.45f));
        fist(lx, ly + 20, ls, true, glow);
        fist(rx, ry + 20, rs, false, glow);
        foot(175 - (int)(40 * k), H + 40 - (int)((H + 40 - 140) * k), 64 - (int)(14 * k));
        return true;
    }
    case A_SLAM:
    {
        int up = t < 0.4f ? (int)(110 * t / 0.4f) : t < 0.5f ? 110 - (int)(140 * (t - 0.4f) / 0.1f) : -30 + (int)(30 * fminf(1, (t - 0.5f) / 0.3f));
        fist(lx + 40, ly - up, ls, true, glow);
        fist(rx - 40, ry - up, rs, false, glow);
        return true;
    }
    case A_GRAB:
    {
        float e = fminf(1, t / 0.3f);
        int ox = (int)(-60 * e), oy = (int)(-60 * e);
        if (t >= 0.3f && t < 0.6f) oy = -80;
        else if (t >= 0.6f) oy = -80 + (int)(110 * fminf(1, (t - 0.6f) / 0.1f));
        fist(lx, ly, ls, true, glow);
        fist(rx + ox, ry + oy, rs, false, glow);
        return true;
    }
    case A_FIREARROW:
    {
        float e = fminf(1, t / 0.3f);
        fist(lx + (int)(70 * e), ly - (int)(40 * e), ls, true, glow);
        if (act_stage == 0)
        {
            fist(rx + (int)(15 * e), ry + (int)(15 * e), rs, false, glow);
            hand_orb(lx + (int)(70 * e), ly - (int)(40 * e) - 30, 6 + (int)(9 * fminf(1, t / 0.9f)) + rnd(3), HEX(0xA03000), HEX(0xFF9020), HEX(0xFFF0A0));
        }
        else fist(rx - 60, ry - 50, rs, false, glow);
        return true;
    }
    case A_AWAKEN:
        if (ch == 0) return false;
        {
            int j = rnd(5) - 2;
            uint16_t g = t > 1.1f ? cut_tint[ch] : 0;
            fist(120 + j, 185, 46, true, g);
            fist(200 - j, 185, 46, false, g);
        }
        return true;
    default:
        return false;
    }
    float p = fminf(ph, 1);
    if (swipe)
    {
        // a claw swipe across the screen, with a trail
        int x0 = hand ? 255 : 65, x1 = hand ? 95 : 225;
        int cx = x0 + (int)((x1 - x0) * p), cy = 120 + (int)(80 * p);
        uint16_t tc = awk() ? HEX(0xFF4058) : C_WHITE;
        for (int k = 0; k < 3; k++)
            line(lcd_framebuffer(), x0, 120 + k * 7, cx, cy + k * 7 - 14, tc);
        if (hand) { fist(lx, ly, ls, true, glow); fist(cx, cy, rs - 6, false, glow); }
        else { fist(rx, ry, rs, false, glow); fist(cx, cy, ls - 6, true, glow); }
        return true;
    }
    float e = sinf(PI_F * p);
    if (hand == 0) { lx += (int)((tx - 20 - lx) * e); ly += (int)((ty - ly) * e); ls -= (int)(12 * e); fist(rx, ry, rs, false, glow); fist(lx, ly, ls, true, glow); }
    else { rx += (int)((tx - rx) * e); ry += (int)((ty - ry) * e); rs -= (int)(12 * e); fist(lx, ly, ls, true, glow); fist(rx, ry, rs, false, glow); }
    return true;
}

static void ring(uint16_t *fb, int cx, int cy, int r, uint16_t c)
{
    int n = r * 7 + 8;
    for (int i = 0; i < n; i++)
    {
        float a = i * 2 * PI_F / n;
        int x = cx + (int)(cosf(a) * r), y = cy + (int)(sinf(a) * r);
        if (x >= 0 && x + 1 < W && y >= 0 && y < H) { fb[y * W + x] = c; fb[y * W + x + 1] = c; }
    }
}

static void draw_slash(uint16_t *fb, orb_t *o)
{
    float sx, sy, dep, sc;
    if (!project(o->x, o->y, o->z, &sx, &sy, &dep, &sc)) return;
    int R = (int)(o->r * sc);
    if (R < 3) R = 3;
    if (R > 120) R = 120;
    for (int xx = -R; xx <= R; xx++)
    {
        int x = (int)sx + xx;
        if (x < 0 || x >= W || zbuf[x] < dep) continue;
        float u = (float)xx / R, k = 1 - u * u;
        int yc = (int)sy - (int)(R * 0.35f * k);
        int th = 1 + (int)(3 * k * R / 30);
        for (int j = -th; j <= th; j++)
        {
            int y = yc + j;
            if (y >= 0 && y < H) fb[y * W + x] = j == 0 ? C_WHITE : blend(fb[y * W + x], awk() ? HEX(0xFF3048) : HEX(0xFFB0B8), 170);
        }
    }
}

static void draw_hands(uint16_t *fb)
{
    float b = sinf(bob_ph) * 4 * bob_amt;
    int sh = shake > 0 ? rnd((int)shake * 2 + 1) - (int)shake : 0;
    int lx = 80, ly = 206 + (int)b + sh, rx = 240, ry = 206 - (int)b + sh;
    int ls = 44, rs = 44;
    uint16_t glow = awk() ? HEX(0x8FE0FF) : 0;
    float t = act_t;
    int kick = -1;                 // 0..100 = a kick is happening (how far)
    if (hands_extra(lx, ly, rx, ry, glow)) return;
    if (act == A_PUNCH || act == A_FLURRY || act == A_STRIKE)
    {
        float ph = act == A_FLURRY ? fmodf(t, 0.1f) / 0.1f : t / act_len;
        if (act == A_FLURRY && act_stage >= 9) ph = fminf(1, (t - 0.85f) / 0.15f);
        float e = sinf(PI_F * fminf(ph, 1));
        int tx = 160, ty = act == A_STRIKE ? 130 : 150;
        bool both = act == A_FLURRY && act_stage >= 9;
        if (act == A_STRIKE) glow = HEX(0xFFD040);
        if (punch_hand == 0 && !both) { lx += (int)((tx - 10 - lx) * e); ly += (int)((ty - ly) * e); ls -= (int)(12 * e); }
        else { rx += (int)((tx + 10 - rx) * e); ry += (int)((ty - ry) * e); rs -= (int)(12 * e); }
    }
    else if (act == A_KICK)
    {
        float ph = t < 0.33f ? t / 0.33f : (t - 0.33f) / 0.37f;
        kick = (int)(100 * sinf(PI_F * fminf(ph, 1)));
        ly += 20; ry += 20;
    }
    else if (act == A_PULL)
    {
        float e = fminf(1, t / 0.15f);
        if (t < 0.4f)
        {
            rx -= (int)(30 * e); ry -= (int)(46 * e);
            fist(lx, ly, ls, true, glow);
            fist(rx, ry, rs, false, glow);
            hand_orb(rx, ry - 28, 8 + (int)(3 * sinf(millis() / 50.0f)), HEX(0x2060FF), HEX(0x80C8FF), C_WHITE);
            return;
        }
        kick = (int)(100 * sinf(PI_F * fminf(1, (t - 0.4f) / 0.35f)));
        ly += 20; ry += 20;
    }
    else if (act == A_BURST || act == A_MAXRED)
    {
        float fire = act == A_BURST ? 0.3f : 0.35f;
        float e = act_stage == 0 ? fminf(1, t / fire) : fmaxf(0, 1 - (t - fire) / 0.2f);
        rx -= (int)(40 * e); ry -= (int)(40 * e);
        fist(lx, ly, ls, true, glow);
        fist(rx, ry, rs, false, glow);
        if (act_stage == 0)
        {
            int r = (act == A_MAXRED ? 7 : 4) + (int)((act == A_MAXRED ? 14 : 10) * e);
            bool nova = act == A_MAXRED && d.hp > 0 && d.hp <= LOW_HP;
            if (nova) r += rnd(5);
            hand_orb(rx, ry - 28, r, HEX(0xA01810), nova ? HEX(0xFFC090) : HEX(0xFF5040), C_WHITE);
        }
        return;
    }
    else if (act == A_MAXBLUE)
    {
        float e = fminf(1, t / 0.4f);
        rx -= (int)(50 * e); ry -= (int)(50 * e);
        fist(lx, ly, ls, true, glow);
        fist(rx, ry, rs, false, glow);
        if (act_stage == 0) hand_orb(rx, ry - 30, 6 + (int)(14 * e), HEX(0x4080FF), HEX(0x2848D8), HEX(0x020108));
        return;
    }
    else if (act == A_LANCE)
    {
        float e = fminf(1, t / 1.15f);
        lx += (int)(40 * fminf(1, t / 0.2f)); rx -= (int)(40 * fminf(1, t / 0.2f));
        ly -= 40; ry -= 40;
        fist(lx, ly, ls, true, glow);
        fist(rx, ry, rs, false, glow);
        if (act_stage == 0)
        {
            int bx = (int)(lx + (160 - lx) * e), by = ly - 30;
            int cx2 = (int)(rx + (160 - rx) * e);
            int r = 6 + (int)(6 * e);
            if (e < 0.95f)
            {
                hand_orb(bx, by, r, HEX(0x2060FF), HEX(0x80C8FF), C_WHITE);
                hand_orb(cx2, by, r, HEX(0xA01810), HEX(0xFF5040), C_WHITE);
            }
            else hand_orb(160, by, 20, HEX(0x5010B0), HEX(0xB060FF), C_WHITE);
        }
        return;
    }
    else if (act == A_AWAKEN)
    {
        // hands go up to the visor, pull it down, then go back
        int up;
        if (t < 0.45f) up = (int)(170 * t / 0.45f);
        else if (t < 1.1f) up = 170 - (int)(200 * (t - 0.45f) / 0.65f);
        else up = -30 + (int)(fminf(1, (t - 1.1f) / 0.3f) * 30);
        lx += (int)(40 * fminf(1, t / 0.45f)); rx -= (int)(40 * fminf(1, t / 0.45f));
        ly -= up; ry -= up;
        glow = t > 1.1f ? HEX(0x8FE0FF) : 0;
    }
    else if (act == A_DOMAIN)
    {
        float e = fminf(1, t / 0.3f);
        ly -= (int)(50 * e); ry -= (int)(50 * e);
        lx += (int)(55 * e); rx -= (int)(55 * e);
        glow = HEX(0xC090FF);
    }
    else if (dash_t > 0) { ly += 14; ry += 14; }
    if (punch_hand == 0) { fist(rx, ry, rs, false, glow); fist(lx, ly, ls, true, glow); }
    else { fist(lx, ly, ls, true, glow); fist(rx, ry, rs, false, glow); }
    if (kick >= 0)
    {
        int second = act == A_KICK && t >= 0.33f;
        int fx = second ? 135 : 185, fy = H + 40 - (H + 40 - 140) * kick / 100;
        foot(fx, fy, 64 - 14 * kick / 100);
    }
}

static void line(uint16_t *fb, int x0, int y0, int x1, int y1, uint16_t c)
{
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1, e = dx + dy;
    for (int n = 0; n < 2000; n++)
    {
        if (x0 >= 0 && x0 < W && y0 >= 0 && y0 < H) fb[y0 * W + x0] = c;
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * e;
        if (e2 >= dy) { e += dy; x0 += sx; }
        if (e2 <= dx) { e += dx; y0 += sy; }
    }
}

// the old picture breaks like glass and the pieces fly away
static void draw_shatter(uint16_t *fb)
{
    float t = SHAT_LEN - shat_t;
    float mt = t < 0.07f ? 0 : t - 0.07f;
    const int CW = W / SHX, CH = H / SHY;
    int inset = (int)(mt * 26);
    for (int i = 0; i < SHX * SHY; i++)
    {
        int ox = (int)(shard_vx[i] * mt), oy = (int)(shard_vy[i] * mt + 700 * mt * mt);
        int sx0 = (i % SHX) * CW, sy0 = (i / SHX) * CH;
        for (int yy = inset; yy < CH - inset; yy++)
        {
            int dy = sy0 + yy + oy;
            if (dy < 0 || dy >= H) continue;
            const uint16_t *src = shot + (sy0 + yy) * W + sx0;
            uint16_t *dst = fb + dy * W;
            for (int xx = inset; xx < CW - inset; xx++)
            {
                int dx = sx0 + xx + ox;
                if (dx < 0 || dx >= W) continue;
                bool edge = xx == inset || yy == inset || xx == CW - inset - 1 || yy == CH - inset - 1;
                dst[dx] = edge ? blend(src[xx], C_WHITE, 200) : blend(src[xx], HEX(0xD8ECFF), 40);
            }
        }
    }
    if (t < 0.12f)
        for (int i = 0; i < 10; i++)
        {
            int mx = (W / 2 + crack_x[i]) / 2 + (int)(hsh(i * 7) % 30) - 15, my = (H / 2 + crack_y[i]) / 2 + (int)(hsh(i * 11) % 30) - 15;
            line(fb, W / 2, H / 2, mx, my, C_WHITE);
            line(fb, mx, my, crack_x[i], crack_y[i], C_WHITE);
        }
}

static void draw_cutscene(uint16_t *fb)
{
    float t = act_t;
    // the visor: slides into view, then gets pulled down past your eyes
    if (ch == 0 && t < 1.1f)
    {
        int vy = t < 0.45f ? -80 + (int)(80 * t / 0.45f) : (int)(260 * (t - 0.45f) / 0.65f);
        for (int y = vy; y < vy + 80; y++)
        {
            if (y < 0 || y >= H) continue;
            uint16_t c = ((y - vy) % 9 == 0) ? HEX(0x26262E) : HEX(0x121218);
            for (int x = 0; x < W; x++) fb[y * W + x] = c;
        }
        // the eyes are covered: dark above the visor too
        if (vy > 0) dim_rect(fb, 0, 0, W, vy, HEX(0x000000), 120);
    }
    else dim_rect(fb, 0, 0, W, H, cut_tint[ch], 30 + (int)(20 * sinf(t * 8)));
    // black bars like a movie
    int bh = (int)(28 * fminf(1, t / 0.3f));
    gfx_rect(0, 0, W, bh, 0);
    gfx_rect(0, H - bh, W, bh, 0);
    // text boxes
    const char *txt = NULL;
    int nchar = 0;
    if (t > 1.0f && t < 2.2f) { txt = cut_a[ch]; nchar = (int)((t - 1.0f) * 20); }
    else if (t >= 2.2f) { txt = cut_b[ch]; nchar = (int)((t - 2.2f) * 24); }
    if (txt)
    {
        char s[40];
        int len = strlen(txt);
        if (nchar > len) nchar = len;
        memcpy(s, txt, nchar);
        s[nchar] = 0;
        gfx_round_rect(18, 160, W - 36, 40, 8, C_WHITE);
        gfx_round_rect(20, 162, W - 40, 36, 7, HEX(0x0A0E18));
        gfx_text(32, 172, s, F_BOLD, C_WHITE, 0);
    }
}

static void draw_hud(uint16_t *fb, bool b_held)
{
    int64_t now = millis();
    char s[40];
    // the dummy's health (top)
    dim_rect(fb, 80, 3, 160, 25, HEX(0x05070C), 175);
    gfx_text(86, 4, "Training Dummy", F_BOLD_S, C_WHITE, 0);
    snprintf(s, sizeof(s), "%d/%d", d.hp, DHP);
    gfx_text(234 - gfx_text_width(s, F_SMALL), 4, s, F_SMALL, C_MUTED, 0);
    bar(86, 19, 148, 5, d.hp / (float)DHP, d.hp > DHP / 2 ? C_GREEN : d.hp > LOW_HP ? C_ORANGE : C_RED);
    // combo
    if (combo_t > 0 && combo > 1)
    {
        snprintf(s, sizeof(s), "%d HITS", combo);
        int cx = W - 36;
        gfx_text_center(cx + 1, 9, s, F_BOLD, 0);
        gfx_text_center(cx, 8, s, F_BOLD, combo >= 20 ? C_PINK : combo >= 10 ? C_ORANGE : C_WHITE);
    }
    // Star Sight (the ultimate bar) and your health
    bool full = meter >= 100;
    char lab[40];
    snprintf(lab, sizeof(lab), awk() ? "%s - ON" : full ? "%s - press D!" : "%s", ult_name[ch]);
    uint16_t lc = awk() ? ult_col[ch] : full ? ((now / 250) % 2 ? C_WHITE : C_YELLOW) : HEX(0xC8B8F0);
    gfx_text_center(W / 2 + 1, 177, lab, F_BOLD_S, 0);
    gfx_text_center(W / 2, 176, lab, F_BOLD_S, lc);
    if (awk()) bar(70, 192, 180, 5, awake_t / awake_len[ch], ult_col[ch]);
    else bar(70, 192, 180, 5, meter / 100, full && (now / 250) % 2 ? C_WHITE : C_PURPLE);
    bar(70, 201, 180, 6, php / 100, php > 50 ? C_GREEN : php > 25 ? C_ORANGE : C_RED);
    // the moves bar
    for (int i = 0; i < 4; i++)
    {
        int x = 2 + i * 66, y = 211, w = 63, h = 27;
        uint16_t mc = awk() ? mca[ch][i] : mcn[ch][i];
        bool ready = awk() && i == 3 && has_domain() ? !domain_used : cd[i] <= 0;
        dim_rect(fb, x, y, w, h, HEX(0x05070C), 190);
        gfx_rect(x, y, w, 2, ready ? mc : C_DIM);
        if (b_held && ready) gfx_frame(x, y, w, h, 1, mc);
        char num[4];
        snprintf(num, sizeof(num), "%d", i + 1);
        gfx_text(x + 3, y + 4, num, F_BOLD_S, ready ? mc : C_DIM, 0);
        gfx_text(x + 13, y + 3, awk() ? name_awk[ch][i] : name_norm[ch][i], F_SMALL, ready ? C_WHITE : C_DIM, w - 14);
        gfx_text(x + 13, y + 14, move_key[i], F_SMALL, b_held ? C_YELLOW : HEX(0x6A7A90), w - 14);
        if (!ready && !(awk() && i == 3 && has_domain()))
        {
            float frac = cd[i] / (awk() ? cd_awk[ch][i] : cd_norm[ch][i]);
            if (frac > 1) frac = 1;
            int hh = (int)(h * frac);
            dim_rect(fb, x, y + h - hh, w, hh, HEX(0x000000), 120);
            snprintf(num, sizeof(num), "%d", (int)ceilf(cd[i]));
            gfx_text(x + w - 13, y + 14, num, F_BOLD_S, C_ORANGE, 0);
        }
    }
    // the special
    {
        int x = 266, y = 211, w = 52, h = 27;
        bool rec = recallable() != NULL;
        bool ready = rec || spc_cd <= 0;
        uint16_t mc = rec ? HEX(0xFF6050) : HEX(0x9FE8FF);
        dim_rect(fb, x, y, w, h, HEX(0x05070C), 190);
        gfx_rect(x, y, w, 2, ready ? mc : C_DIM);
        if (rec && (now / 150) % 2) gfx_frame(x, y, w, h, 1, mc);
        gfx_text(x + 3, y + 3, rec ? "Recall" : spc_name[ch], F_SMALL, ready ? C_WHITE : C_DIM, w - 4);
        gfx_text(x + 3, y + 14, "A", F_SMALL, HEX(0x6A7A90), w - 4);
        if (!ready)
        {
            int hh = (int)(h * fminf(1, spc_cd / SPC_CD));
            dim_rect(fb, x, y + h - hh, w, hh, HEX(0x000000), 120);
            snprintf(s, sizeof(s), "%d", (int)ceilf(spc_cd));
            gfx_text(x + w - 13, y + 14, s, F_BOLD_S, C_ORANGE, 0);
        }
    }
    // hints and big banners
    if (b_held) show_hint("Push the stick to pick a move");
    if (hint_t > 0)
    {
        int hw = gfx_text_width(hint, F_SMALL);
        dim_rect(fb, W / 2 - hw / 2 - 6, 154, hw + 12, 17, HEX(0x05070C), 170);
        gfx_text_center(W / 2, 155, hint, F_SMALL, C_WHITE);
    }
    if (banner_t > 0)
    {
        int sc = gfx_text_width(banner, F_BOLD) * 2 < W - 16 ? 2 : 1;
        int bw = gfx_text_width(banner, F_BOLD) * sc;
        int y = 58 - (int)(fmaxf(0, banner_t - 1.4f) * 80);
        gfx_text_big(W / 2 - bw / 2 + 2, y + 2, banner, F_BOLD, 0, sc);
        gfx_text_big(W / 2 - bw / 2, y, banner, F_BOLD, banner_col, sc);
    }
}

static void render_all(bool b_held)
{
    uint16_t *fb = lcd_framebuffer();
    dirx = cosf(pa); diry = sinf(pa);
    plx = -diry * FOVK; ply = dirx * FOVK;
    int sh = shake > 0 ? rnd((int)shake * 2 + 1) - (int)shake : 0;
    hz = H / 2 + (int)(sinf(bob_ph * 2) * 2.5f * bob_amt) + sh;
    render_floor(fb);
    render_walls(fb);
    render_sprites(fb);
    if (dsx >= 0)
        for (int i = 0; i < 6; i++)
            if (mark_t[i] > 0)
            {
                int cx = dsx, cy = dsy + dsh / 2, L = dsh * 6 / 10;
                int dx = (int)(cosf(mark_a[i]) * L), dy = (int)(sinf(mark_a[i]) * L);
                uint16_t c = mark_t[i] > 0.15f ? C_WHITE : HEX(0xFF3040);
                line(fb, cx - dx, cy - dy, cx + dx, cy + dy, c);
                line(fb, cx - dx, cy - dy + 1, cx + dx, cy + dy + 1, c);
            }
    if (domain_t > 0 && ch == 2)
    {
        // Blade Temple: everything turns red and slashes fly everywhere
        dim_rect(fb, 0, 0, W, H, HEX(0x700010), 70);
        for (int i = 0; i < 4; i++)
        {
            int x0 = rnd(W), y0 = rnd(H), L = 40 + rnd(80);
            float a = rnd(314) / 100.0f;
            line(fb, x0, y0, x0 + (int)(cosf(a) * L), y0 + (int)(sinf(a) * L), rnd(2) ? C_WHITE : HEX(0xFF6070));
        }
    }
    draw_hands(fb);
    if (ch == 1 && awk() && act != A_AWAKEN)
    {
        // Extreme Focus: punch when the ring touches the middle = PERFECT STRIKE
        float p = focus_phase();
        bool win = focus_window(p);
        int r = p < 0.06f ? 12 : 12 + (int)(50 * (1 - p));
        ring(fb, W / 2, 112, 12, win ? C_YELLOW : HEX(0x806040));
        ring(fb, W / 2, 112, r, win ? C_YELLOW : HEX(0xFF8C5A));
    }
    if (shat_t > 0 && shot) draw_shatter(fb);
    if (act == A_DOMAIN && act_stage == 0)
    {
        int r = (int)(act_t / act_len * 230);
        gfx_circle(W / 2, H / 2, r + 4, ch == 2 ? HEX(0xFF5060) : HEX(0xD8B8FF));
        gfx_circle(W / 2, H / 2, r, ch == 2 ? HEX(0x300008) : HEX(0x0A0618));
        for (int i = 0; i < 30; i++)
        {
            float a = i * 0.7f + act_t, rr = (hsh(i * 31) % 100) / 100.0f * r;
            int x = W / 2 + (int)(cosf(a) * rr), y = H / 2 + (int)(sinf(a) * rr);
            if (x >= 0 && x < W && y >= 0 && y < H) fb[y * W + x] = C_WHITE;
        }
    }
    if (act == A_AWAKEN) draw_cutscene(fb);
    if (flash_t > 0) dim_rect(fb, 0, 0, W, H, flash_col, (int)(fminf(flash_t, 0.4f) / 0.4f * 180));
    if (act != A_AWAKEN) draw_hud(fb, b_held);
}

// ---------------------------------------------------------------- title screen

static bool title(void)
{
    reset();
    ch = score_load("sorc_ch", 0);
    if (ch < 0 || ch >= NCH) ch = 0;
    float a = 0;
    while (1)
    {
        a += 0.012f;
        pa = a;
        px = 8.0f - cosf(a) * 2.5f; py = 7.5f - sinf(a) * 2.5f;   // circle around the dummy
        d.x = 8.0f; d.y = 7.5f;
        uint16_t *fb = lcd_framebuffer();
        dirx = cosf(pa); diry = sinf(pa);
        plx = -diry * FOVK; ply = dirx * FOVK;
        hz = H / 2;
        render_floor(fb);
        render_walls(fb);
        render_sprites(fb);
        dim_rect(fb, 10, 8, W - 20, H - 16, HEX(0x05070C), 185);
        gfx_text_big(W / 2 - gfx_text_width("SORCERY CLASH", F_BOLD), 14, "SORCERY CLASH", F_BOLD, HEX(0xC8A8FF), 2);
        gfx_text_center(W / 2, 45, "Training room - choose your fighter", F_SMALL, C_MUTED);
        // the fighter card
        gfx_round_rect(40, 62, W - 80, 52, 10, ch_col[ch]);
        gfx_round_rect(42, 64, W - 84, 48, 9, HEX(0x0E1420));
        gfx_text_center(W / 2, 67, ch_name[ch], F_BOLD, ch_col[ch]);
        gfx_text_center(W / 2, 85, ch_about[ch], F_SMALL, C_WHITE);
        char s[48];
        snprintf(s, sizeof(s), "Ult: %s", ult_name[ch]);
        gfx_text_center(W / 2, 98, s, F_SMALL, ult_col[ch]);
        gfx_triangle(22, 88, 34, 76, 34, 100, C_WHITE);
        gfx_triangle(W - 22, 88, W - 34, 76, W - 34, 100, C_WHITE);
        for (int i = 0; i < NCH; i++) gfx_circle(W / 2 - 12 + i * 12, 120, 3, i == ch ? ch_col[ch] : C_DIM);
        static const char *lines[] = {
            "Stick: walk + turn      A: punch",
            "Hold B + push the stick: moves 1-4",
            "C: special     Joystick click: dash",
            "D: ult when the bar is full",
            "#: pause",
        };
        for (int i = 0; i < 5; i++) gfx_text(30, 130 + i * 15, lines[i], F_SMALL, C_WHITE, 0);
        if ((millis() / 500) % 2) gfx_text_center(W / 2, 210, "Left/Right: fighter   A: fight!   B: back", F_BOLD_S, C_YELLOW);
        lcd_flush();
        input_event_t ev = game_input();
        int tx, ty;
        if (ev == EV_LEFT) { ch = (ch + NCH - 1) % NCH; SFX_MOVE(); }
        else if (ev == EV_RIGHT) { ch = (ch + 1) % NCH; SFX_MOVE(); }
        else if (touch_enabled() && touch_tap(&tx, &ty))
        {
            if (tx < 60) { ch = (ch + NCH - 1) % NCH; SFX_MOVE(); }
            else if (tx > W - 60) { ch = (ch + 1) % NCH; SFX_MOVE(); }
            else ev = EV_SELECT;
        }
        if (ev == EV_SELECT) { score_save("sorc_ch", ch); SFX_SELECT(); return true; }
        if (ev == EV_STOP) return false;
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

// ---------------------------------------------------------------- main loop

static bool key(gpio_num_t p) { return input_pin(p); }

void game_sorcery(void)
{
    if (!make_textures()) return;
    if (!title()) return;
    while (input_click_held()) vTaskDelay(pdMS_TO_TICKS(10));
    reset();
    show_hint("Walk to the dummy and punch it!");
    memset(vo, 0, sizeof(vo));
    sq_head = sq_tail = 0;
    sfx_set_render(audio);
    bool pa_prev = false, psw_prev = false, p3_prev = false, pst_prev = true, pse_prev = true, touch_prev = false;
    int dir_prev = 0;
    int64_t last = millis();
    while (1)
    {
        int64_t now = millis();
        float dt = (now - last) / 1000.0f;
        last = now;
        if (dt > 0.05f) dt = 0.05f;

        input_event_t ev = input_poll();
        if (ev == EV_EXIT) { sfx_set_render(NULL); exit_to_bootmenu(); }
        bool ka = key(PIN_BTN_A), ksw = key(PIN_JOY_SW), kb = key(PIN_BTN_B), k3 = key(PIN_BTN_STOP);
        bool kst = key(PIN_BTN_START), kse = key(PIN_BTN_SELECT);
        int jx = input_joy_x(), jy = input_stick_y();

        if (kst && !pst_prev)
        {
            sfx_set_render(NULL);
            pause_result_t r = game_pause_menu("SORCERY CLASH");
            if (r == PAUSE_QUIT) break;
            if (r == PAUSE_RESTART) { reset(); show_hint("Fresh start!"); }
            memset(vo, 0, sizeof(vo));
            sfx_set_render(audio);
            last = millis();
            pst_prev = true; pa_prev = ka; psw_prev = ksw; p3_prev = k3;
            continue;
        }

        bool cut = act == A_AWAKEN;
        // moves: hold B and push the stick
        int dir = 0;
        if (kb && !cut)
        {
            if (jy < -60) dir = 1;
            else if (jx > 60) dir = 2;
            else if (jy > 60) dir = 3;
            else if (jx < -60) dir = 4;
            if (dir && dir != dir_prev) use_move(dir - 1);
        }
        dir_prev = dir;
        if (!cut)
        {
            if (ka && !pa_prev) punch();
            if (k3 && !p3_prev) special();
            if (ksw && !psw_prev && dash_cd <= 0 && act != A_LANCE)
            {
                dash_t = 0.17f; dash_cd = 1.0f;
                dash_dir = jy > 40 ? -1 : 1;
                play(S_DASH);
            }
            if (kse && !pse_prev) try_awaken();
            if (touch_enabled())
            {
                int tx, ty;
                bool down = touch_read(&tx, &ty);
                if (down && !touch_prev)
                {
                    if (ty >= 209) { if (tx < 264) use_move(tx / 66 > 3 ? 3 : tx / 66); else special(); }
                    else if (ty >= 172) try_awaken();
                    else punch();
                }
                touch_prev = down;
            }
        }
        pa_prev = ka; psw_prev = ksw; p3_prev = k3; pst_prev = kst; pse_prev = kse;

        // walking and turning
        float speed = 0, turn = 0;
        if (!kb)
        {
            turn = jx / 100.0f * 2.6f;
            speed = -jy / 100.0f * 2.7f;
        }
        if (cut || act == A_LANCE || act == A_DOMAIN) { speed = 0; turn = cut ? 0 : turn * 0.4f; }
        else if (act != A_NONE) speed *= 0.5f;
        if (awk()) speed *= 1.15f;
        pa += turn * dt;
        dirx = cosf(pa); diry = sinf(pa);
        float mv = speed * dt;
        if (dash_t > 0) { mv = dash_dir * 9.5f * dt; dash_t -= dt; if (rnd(2)) spark(px + dirx * 0.8f, py + diry * 0.8f, 0.2f, HEX(0xC8D8F0), 1, 0.5f); }
        move_player(dirx * mv, diry * mv);
        float moving = fabsf(speed) > 0.2f ? 1.0f : 0.0f;
        bob_amt += (moving - bob_amt) * fminf(1, dt * 8);
        bob_ph += dt * 9 * bob_amt;

        // timers
        for (int i = 0; i < 4; i++) if (cd[i] > 0) { cd[i] -= dt; if (cd[i] <= 0) cd[i] = 0; }
        if (spc_cd > 0) spc_cd -= dt;
        if (dash_cd > 0) dash_cd -= dt;
        if (punch_lock > 0) punch_lock -= dt;
        if (m1_reset > 0) m1_reset -= dt;
        if (combo_t > 0) { combo_t -= dt; if (combo_t <= 0) combo = 0; }
        if (flash_t > 0) flash_t -= dt;
        if (banner_t > 0) banner_t -= dt;
        if (hint_t > 0) hint_t -= dt;
        if (shat_t > 0) shat_t -= dt;
        for (int i = 0; i < 6; i++) if (mark_t[i] > 0) mark_t[i] -= dt;
        if (domain_t > 0 && ch == 2 && d.hp > 0 && !cut)
        {
            dom_tick -= dt;
            if (dom_tick <= 0) { dom_tick = 0.18f; hit_dummy(2, 0, 0, 0, 5, S_SLASH, C_WHITE); add_mark(); }
        }
        if (ch == 1 && awk() && !cut) { float fp = focus_phase(); if (fp < focus_last) play(S_BEAT); focus_last = fp; }
        if (shake > 0) { shake -= dt * 30; if (shake < 0) shake = 0; }
        if (php < 100) php = fminf(100, php + dt * 2);
        if (domain_t > 0)
        {
            domain_t -= dt;
            if (rnd(3) == 0) spark(px + (rnd(80) - 40) / 10.0f, py + (rnd(80) - 40) / 10.0f, 1.2f, rnd(2) ? C_WHITE : HEX(0xB8A0FF), 1, 0.3f);
            if (domain_t <= 0) { domain_t = 0; show_hint("The domain is gone"); }
        }
        if (awake_t > 0 && !cut)
        {
            awake_t -= dt;
            if (awake_t <= 0) { awake_t = 0; domain_t = 0; for (int i = 0; i < 4; i++) cd[i] = 0; show_hint("Awakening is over"); }
        }

        update_act(dt);
        if (!cut) { update_dummy(dt); update_world(dt); }
        render_all(kb);
        lcd_flush();
        vTaskDelay(1);
    }
    sfx_set_render(NULL);
    while (input_click_held()) vTaskDelay(pdMS_TO_TICKS(10));
}
