// Ragdoll Lab: a physics sandbox. Drop ragdolls, boxes, bricks, planks, balls, ducks, melons, balloons
// and bombs, grab them, throw them, freeze them, blow them up. Everything is points and sticks (Verlet physics).
// With the motion sensor: SHAKE the device and everything in the box gets thrown around (and the
// ragdolls get hurt when they hit the walls), tilt it and things slide that way.
//
//   Stick: move the hand    A / click (hold): use the thing from the side bar
//   SELECT: open / close the side bar    B: freeze / unfreeze time    GPIO3: BOOM at the hand
//   START: menu (settings, clear, quit)    Touch: your finger is the hand, tap the tab on the right = side bar
#include "games.h"
#include "fx.h"
#include "ui.h"
#include "touch.h"
#include "mpu.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>

#define W SCREEN_W
#define H SCREEN_H
#define TOPY 22
#define FLOOR (H - 8)
#define MAXPT 260
#define MAXST 400
#define MAXOBJ 36
#define MAXPAR 140
#define SBW 112          // side bar width

typedef struct { float x, y, ox, oy, r, gm, im; int obj; } pt_t;     // gm: gravity factor, im: 1/mass
typedef struct { int16_t a, b; float len; bool show; } stk_t;
enum { O_RAGDOLL, O_BOX, O_BRICK, O_PLANK, O_BALL, O_DUCK, O_MELON, O_BALLOON, O_BOMB, NOTYPE };
typedef struct { bool on, frozen; int type, p0, np, s0, ns; uint16_t col; float hp, timer, ouch; } obj_t;
typedef struct { float x, y, vx, vy, life; uint16_t c; } par_t;

static EXT_RAM_BSS_ATTR pt_t pt[MAXPT];
static EXT_RAM_BSS_ATTR stk_t st[MAXST];
static EXT_RAM_BSS_ATTR obj_t ob[MAXOBJ];
static EXT_RAM_BSS_ATTR par_t par[MAXPAR];
static int npt, nst;
static float hx = W / 2, hy = H / 2, shake, boom_r, boom_x, boom_y, thud_cool, hurt_cool;
static int grab = -1, colour_i;
static bool world_frozen, bar_open, use_tilt;
static float tilt_gx;

// side bar entries
enum { E_RAGDOLL, E_BOX, E_BRICK, E_PLANK, E_BALL, E_DUCK, E_MELON, E_BALLOON, E_BOMB, E_RANDOM,
       E_GRAB, E_BOOM, E_HEAL, E_ICE, E_DELETE, E_FREEZE, NENTRY };
static const char *entry_name[NENTRY] = {"Ragdoll", "Box", "Brick", "Plank", "Ball", "Duck", "Melon", "Balloon", "Bomb", "Random!",
                                         "Grab", "Boom", "Heal", "Ice", "Delete", "Freeze all"};
static int tool = E_RAGDOLL, bar_sel = 0, bar_top = 0;

// settings (saved)
static int set_grav = 2, set_speed = 1, set_bounce = 1, set_tough = 1, set_bars = 1, set_shake = 1, set_tiltg = 1;
static const char *grav_names[] = {"Off", "Moon", "Normal", "Heavy"};
static const float grav_val[] = {0, 250, 900, 1700};
static const char *speed_names[] = {"Slow-mo", "Normal", "Fast"};
static const float speed_val[] = {0.3f, 1, 1.6f};
static const char *bounce_names[] = {"Low", "Medium", "Super bouncy"};
static const float bounce_val[] = {0.15f, 0.35f, 0.75f};
static const char *tough_names[] = {"Weak", "Normal", "Strong", "Can't get hurt"};
static const float tough_val[] = {2, 1, 0.45f, 0};
static const char *onoff[] = {"Off", "On"};
static const char *shake_names[] = {"Gentle", "Normal", "CRAZY"};
static const float shake_val[] = {0.5f, 1, 2.2f};

// ---------------------------------------------------------------- building things

static int add_pt(float x, float y, float r, int o, float gm, float im)
{
    if (npt >= MAXPT) return -1;
    pt[npt] = (pt_t){x, y, x, y, r, gm, im, o};
    return npt++;
}
static void add_st(int a, int b, bool show)
{
    if (nst >= MAXST || a < 0 || b < 0) return;
    float dx = pt[a].x - pt[b].x, dy = pt[a].y - pt[b].y;
    st[nst++] = (stk_t){(int16_t)a, (int16_t)b, sqrtf(dx * dx + dy * dy), show};
}

static int new_obj(int type)
{
    for (int i = 0; i < MAXOBJ; i++)
        if (!ob[i].on) { ob[i] = (obj_t){true, false, type, npt, 0, nst, 0, 0, 100, 0, 0}; return i; }
    return -1;
}

// removing an object: pack the arrays together again
static void remove_obj(int o)
{
    obj_t *b = &ob[o];
    int p0 = b->p0, np = b->np, s0 = b->s0, ns = b->ns;
    memmove(&pt[p0], &pt[p0 + np], (npt - p0 - np) * sizeof(pt_t));
    npt -= np;
    memmove(&st[s0], &st[s0 + ns], (nst - s0 - ns) * sizeof(stk_t));
    nst -= ns;
    for (int i = s0; i < nst; i++) { if (st[i].a >= p0) st[i].a -= np; if (st[i].b >= p0) st[i].b -= np; }
    for (int i = 0; i < MAXOBJ; i++)
        if (ob[i].on && i != o)
        {
            if (ob[i].p0 > p0) ob[i].p0 -= np;
            if (ob[i].s0 > s0) ob[i].s0 -= ns;
        }
    b->on = false;
    grab = -1;
}

static const uint16_t shirt_cols[6] = {HEX(0x4AA0FF), HEX(0xFF6A6A), HEX(0x50D870), HEX(0xFFB040), HEX(0xB870FF), HEX(0x40D0D0)};

static void box_shape(int o, float x, float y, float s, float im)
{
    int q = npt;
    add_pt(x - s, y - s, 4, o, 1, im); add_pt(x + s, y - s, 4, o, 1, im); add_pt(x + s, y + s, 4, o, 1, im); add_pt(x - s, y + s, 4, o, 1, im);
    add_pt(x, y - s, 4, o, 1, im); add_pt(x + s, y, 4, o, 1, im); add_pt(x, y + s, 4, o, 1, im); add_pt(x - s, y, 4, o, 1, im);
    static const int S[][2] = {{0, 4}, {4, 1}, {1, 5}, {5, 2}, {2, 6}, {6, 3}, {3, 7}, {7, 0}, {0, 2}, {1, 3}, {4, 6}, {5, 7}};
    for (int i = 0; i < 12; i++) add_st(q + S[i][0], q + S[i][1], i < 8);
}

static void spawn(int type, float x, float y)
{
    if (npt > MAXPT - 14 || nst > MAXST - 20) { fx_play(FX_BAD); return; }
    int o = new_obj(type);
    if (o < 0) { fx_play(FX_BAD); return; }
    obj_t *b = &ob[o];
    switch (type)
    {
    case O_RAGDOLL:
    {
        // 0 head 1 neck 2 chest 3 hip 4,5 left arm 6,7 right arm 8,9 left leg 10,11 right leg
        static const float P[12][2] = {{0, -34}, {0, -26}, {0, -16}, {0, -4}, {-9, -22}, {-16, -14}, {9, -22}, {16, -14},
                                       {-5, 8}, {-6, 20}, {5, 8}, {6, 20}};
        if (y > FLOOR - 22) y = FLOOR - 22;
        if (y < TOPY + 36) y = TOPY + 36;
        for (int i = 0; i < 12; i++) add_pt(x + P[i][0], y + P[i][1], i == 0 ? 7 : 3, o, 1, 1);
        int q = b->p0;
        static const int S[11][2] = {{0, 1}, {1, 2}, {2, 3}, {1, 4}, {4, 5}, {1, 6}, {6, 7}, {3, 8}, {8, 9}, {3, 10}, {10, 11}};
        for (int i = 0; i < 11; i++) add_st(q + S[i][0], q + S[i][1], true);
        add_st(q + 0, q + 2, false);   // keeps the head on straight
        add_st(q + 1, q + 3, false);
        add_st(q + 8, q + 10, false);
        add_st(q + 2, q + 4, false);
        add_st(q + 2, q + 6, false);
        b->col = shirt_cols[colour_i++ % 6];
    } break;
    case O_BOX: box_shape(o, x, y, 14 + rnd(8), 1); b->col = HEX(0xC8904A); break;
    case O_BRICK: box_shape(o, x, y, 9, 0.25f); b->col = HEX(0xA8402C); break;
    case O_PLANK:
    {
        int q = npt;
        for (int i = 0; i < 6; i++) add_pt(x - 35 + i * 14, y, 4, o, 1, 0.8f);
        for (int i = 0; i < 5; i++) add_st(q + i, q + i + 1, true);
        for (int i = 0; i < 4; i++) add_st(q + i, q + i + 2, false);   // stiff
        add_st(q, q + 5, false);
        b->col = HEX(0xB07840);
    } break;
    case O_BALLOON:
    {
        int q = npt;
        add_pt(x, y, 10, o, -0.35f, 2);            // floats up
        add_pt(x, y + 16, 2, o, 1, 3);             // the end of the string
        add_pt(x, y + 30, 2, o, 1, 3);
        add_st(q, q + 1, true);
        add_st(q + 1, q + 2, true);
        b->col = shirt_cols[colour_i++ % 6];
    } break;
    default:
    {
        float r = type == O_BALL ? 8 + rnd(6) : type == O_MELON ? 13 : 9;
        add_pt(x, y, r, o, 1, type == O_MELON ? 0.6f : 1);
        b->col = type == O_BALL ? shirt_cols[colour_i++ % 6] : 0;
        if (type == O_BOMB) b->timer = 3.0f;
    } break;
    }
    b->np = npt - b->p0;
    b->ns = nst - b->s0;
    fx_play(type == O_DUCK ? FX_JUMP : FX_POP);
}

// ---------------------------------------------------------------- effects

static void particles(float x, float y, uint16_t c, int n, float sp)
{
    for (int k = 0; k < n; k++)
    {
        int i = 0;
        while (i < MAXPAR && par[i].life > 0) i++;
        if (i == MAXPAR) i = rnd(MAXPAR);
        float a = rnd(628) / 100.0f, s = sp * (0.3f + rnd(100) / 140.0f);
        par[i] = (par_t){x, y, cosf(a) * s, sinf(a) * s - sp * 0.3f, 0.5f + rnd(50) / 100.0f, c};
    }
}

static void hurt(int o, float dmg)
{
    obj_t *b = &ob[o];
    dmg *= tough_val[set_tough];
    if (b->type != O_RAGDOLL || dmg < 1) return;
    bool was = b->hp > 0;
    b->hp -= dmg;
    b->ouch = 0.6f;
    if (hurt_cool <= 0 && was) { fx_playv(FX_THUD, 0.7f, 1.4f); hurt_cool = 0.15f; }
    if (was && b->hp <= 0) { b->hp = 0; fx_playv(FX_BAD, 0.8f, 0.7f); }
}

static void splat(int o)
{
    float x = pt[ob[o].p0].x, y = pt[ob[o].p0].y;
    particles(x, y, HEX(0xFF4A5A), 18, 260);
    particles(x, y, HEX(0x40A040), 10, 200);
    particles(x, y, HEX(0x202020), 5, 150);
    fx_play(FX_SPLAT);
    remove_obj(o);
}

static void pop_balloon(int o)
{
    particles(pt[ob[o].p0].x, pt[ob[o].p0].y, ob[o].col, 12, 220);
    fx_play(FX_POP);
    fx_playv(FX_BOOM, 0.25f, 3);
    remove_obj(o);
}

static void explode(float x, float y, float power)
{
    fx_play(FX_BOOM);
    shake = 8;
    boom_x = x; boom_y = y; boom_r = 1;
    particles(x, y, HEX(0xFFB040), 24, 320);
    particles(x, y, HEX(0xFFF0A0), 12, 220);
    particles(x, y, HEX(0x606060), 10, 160);
    const float R = 80;
    for (int i = 0; i < npt; i++)
    {
        if (ob[pt[i].obj].frozen) continue;
        float dx = pt[i].x - x, dy = pt[i].y - y, d = sqrtf(dx * dx + dy * dy);
        if (d > R) continue;
        if (d < 1) { dx = 0; dy = -1; d = 1; }
        float imp = (1 - d / R) * power * fminf(1.5f, pt[i].im + 0.3f);
        pt[i].ox = pt[i].x - (pt[i].x - pt[i].ox) - dx / d * imp;
        pt[i].oy = pt[i].y - (pt[i].y - pt[i].oy) - dy / d * imp;
    }
    for (int o = MAXOBJ - 1; o >= 0; o--)
    {
        if (!ob[o].on) continue;
        float dx = pt[ob[o].p0].x - x, dy = pt[ob[o].p0].y - y, d = sqrtf(dx * dx + dy * dy);
        if (d > R) continue;
        if (ob[o].type == O_RAGDOLL) hurt(o, (1 - d / R) * 70);
        else if (ob[o].type == O_MELON) splat(o);
        else if (ob[o].type == O_BALLOON) pop_balloon(o);
        else if (ob[o].type == O_BOMB && ob[o].timer > 0.15f) ob[o].timer = 0.15f;   // chain reaction
    }
}

// shaking the device: everything that isn't frozen gets pushed
static void push_all(float ix, float iy)
{
    for (int i = 0; i < npt; i++)
    {
        if (ob[pt[i].obj].frozen) continue;
        float k = 0.6f + 0.4f * fminf(1, pt[i].im);
        pt[i].ox -= ix * k;
        pt[i].oy -= iy * k;
    }
}

// ---------------------------------------------------------------- physics

static void physics(float dt)
{
    const float g = grav_val[set_grav];
    const float gx = use_tilt && set_tiltg ? tilt_gx * fmaxf(g, 500) : 0;
    for (int i = 0; i < npt; i++)
    {
        pt_t *p = &pt[i];
        if (ob[p->obj].frozen) { p->ox = p->x; p->oy = p->y; continue; }
        float vx = (p->x - p->ox) * 0.995f, vy = (p->y - p->oy) * 0.995f;
        p->ox = p->x; p->oy = p->y;
        float gg = p->gm < 0 ? p->gm * 900 : g * p->gm;      // balloons float even with no gravity
        p->x += vx + gx * (p->gm < 0 ? p->gm : p->gm) * dt * dt;
        p->y += vy + gg * dt * dt;
    }
    // awake ragdolls try to stand up
    if (g > 0)
        for (int o = 0; o < MAXOBJ; o++)
            if (ob[o].on && ob[o].type == O_RAGDOLL && ob[o].hp > 0 && !ob[o].frozen)
            {
                pt_t *head = &pt[ob[o].p0], *f1 = &pt[ob[o].p0 + 9], *f2 = &pt[ob[o].p0 + 11];
                bool feet_down = f1->y > FLOOR - f1->r - 3 || f2->y > FLOOR - f2->r - 3;
                float k = g / 900;
                if (feet_down) { head->y -= 1700 * k * dt * dt; pt[ob[o].p0 + 3].y -= 600 * k * dt * dt; f1->y += 300 * k * dt * dt; f2->y += 300 * k * dt * dt; }
            }
    float bounce = bounce_val[set_bounce];
    for (int it = 0; it < 4; it++)
    {
        for (int s = 0; s < nst; s++)
        {
            pt_t *a = &pt[st[s].a], *b = &pt[st[s].b];
            float dx = b->x - a->x, dy = b->y - a->y, d = sqrtf(dx * dx + dy * dy);
            if (d < 0.001f) continue;
            float wa = ob[a->obj].frozen ? 0 : a->im, wb = ob[b->obj].frozen ? 0 : b->im;
            if (wa + wb <= 0) continue;
            float k = (d - st[s].len) / d / (wa + wb);
            a->x += dx * k * wa; a->y += dy * k * wa;
            b->x -= dx * k * wb; b->y -= dy * k * wb;
        }
        // things bump into each other (heavy things push light things)
        for (int i = 0; i < npt; i++)
            for (int j = i + 1; j < npt; j++)
            {
                if (pt[i].obj == pt[j].obj) continue;
                float dx = pt[j].x - pt[i].x, dy = pt[j].y - pt[i].y, rr = pt[i].r + pt[j].r;
                if (fabsf(dx) > rr || fabsf(dy) > rr) continue;
                float d2 = dx * dx + dy * dy;
                if (d2 >= rr * rr || d2 < 0.0001f) continue;
                float wi = ob[pt[i].obj].frozen ? 0 : pt[i].im, wj = ob[pt[j].obj].frozen ? 0 : pt[j].im;
                if (wi + wj <= 0) continue;
                float d = sqrtf(d2), push = (rr - d) / d / (wi + wj);
                pt[i].x -= dx * push * wi; pt[i].y -= dy * push * wi;
                pt[j].x += dx * push * wj; pt[j].y += dy * push * wj;
            }
        // walls, floor and ceiling (hitting them hard hurts)
        for (int i = 0; i < npt; i++)
        {
            pt_t *p = &pt[i];
            if (ob[p->obj].frozen) continue;
            float r = p->r;
            float vx = p->x - p->ox, vy = p->y - p->oy;
            float hit = 0;
            if (p->y > FLOOR - r)
            {
                hit = vy;
                p->y = FLOOR - r;
                p->oy = p->y + vy * bounce;
                p->ox = p->x - vx * 0.8f;              // friction
            }
            else if (p->y < TOPY + r)
            {
                hit = -vy;
                if (it == 0 && ob[p->obj].type == O_BALLOON && hit > 2 && rnd(4) == 0) { pop_balloon(p->obj); return; }
                p->y = TOPY + r;
                p->oy = p->y + vy * bounce;
            }
            if (p->x < r + 2) { hit = fmaxf(hit, -vx); p->x = r + 2; p->ox = p->x + vx * bounce; }
            if (p->x > W - 2 - r) { hit = fmaxf(hit, vx); p->x = W - 2 - r; p->ox = p->x + vx * bounce; }
            if (it == 0 && hit > 6)
            {
                hurt(p->obj, (hit - 6) * 6);
                if (ob[p->obj].type == O_MELON && hit > 11) { splat(p->obj); return; }
                bool duck = ob[p->obj].type == O_DUCK;
                if (thud_cool <= 0) { fx_playv(duck ? FX_JUMP : FX_THUD, fminf(1, hit / 12), duck ? 1.6f : 1); thud_cool = 0.08f; }
            }
        }
    }
}

// ---------------------------------------------------------------- drawing

static void thick(int x0, int y0, int x1, int y1, int r, uint16_t c)
{
    int dx = abs(x1 - x0), dy = abs(y1 - y0), n = (dx > dy ? dx : dy) / 2 + 1;
    for (int i = 0; i <= n; i++) gfx_circle(x0 + (x1 - x0) * i / n, y0 + (y1 - y0) * i / n, r, c);
}

// a little picture for the side bar
static void entry_icon(int e, int cx, int cy)
{
    switch (e)
    {
    case E_RAGDOLL: gfx_circle(cx, cy - 5, 3, HEX(0xF0C8A0)); gfx_rect(cx - 1, cy - 2, 3, 6, HEX(0x4AA0FF)); gfx_rect(cx - 4, cy - 1, 9, 2, HEX(0x4AA0FF)); gfx_rect(cx - 2, cy + 4, 2, 4, HEX(0x3050A0)); gfx_rect(cx + 1, cy + 4, 2, 4, HEX(0x3050A0)); break;
    case E_BOX: gfx_rect(cx - 6, cy - 6, 12, 12, HEX(0xC8904A)); gfx_frame(cx - 6, cy - 6, 12, 12, 1, HEX(0x7A5028)); break;
    case E_BRICK: gfx_rect(cx - 6, cy - 4, 12, 8, HEX(0xA8402C)); break;
    case E_PLANK: gfx_rect(cx - 8, cy - 2, 16, 4, HEX(0xB07840)); break;
    case E_BALL: gfx_circle(cx, cy, 6, HEX(0x50D870)); gfx_circle(cx - 2, cy - 2, 2, C_WHITE); break;
    case E_DUCK: gfx_circle(cx, cy + 1, 6, HEX(0xFFE040)); gfx_circle(cx + 2, cy - 4, 4, HEX(0xFFE040)); gfx_rect(cx + 5, cy - 4, 4, 2, HEX(0xFF8C20)); break;
    case E_MELON: gfx_circle(cx, cy, 7, HEX(0x2E8A3A)); gfx_rect(cx - 1, cy - 5, 2, 10, HEX(0x1A5A24)); break;
    case E_BALLOON: gfx_circle(cx, cy - 2, 6, HEX(0xFF6A6A)); gfx_rect(cx, cy + 4, 1, 5, C_WHITE); break;
    case E_BOMB: gfx_circle(cx, cy + 1, 6, HEX(0x202024)); gfx_rect(cx, cy - 8, 1, 3, HEX(0x8A7A68)); gfx_rect(cx - 1, cy - 9, 3, 2, C_YELLOW); break;
    case E_RANDOM: gfx_text_center(cx, cy - 8, "?", F_BOLD, C_YELLOW); break;
    case E_GRAB: gfx_circle(cx, cy, 5, C_WHITE); gfx_circle(cx, cy, 3, HEX(0x2A3040)); break;
    case E_BOOM:
        for (int i = 0; i < 8; i++) { float a = i * 0.785f; gfx_rect(cx + (int)(cosf(a) * 5), cy + (int)(sinf(a) * 5), 3, 3, HEX(0xFFB040)); }
        gfx_circle(cx, cy, 3, HEX(0xFFF0A0)); break;
    case E_HEAL: gfx_rect(cx - 6, cy - 2, 12, 4, C_GREEN); gfx_rect(cx - 2, cy - 6, 4, 12, C_GREEN); break;
    case E_ICE:
    case E_FREEZE:
        for (int i = 0; i < 3; i++) { float a = i * 1.047f; for (int k = -6; k <= 6; k++) gfx_rect(cx + (int)(cosf(a) * k), cy + (int)(sinf(a) * k), 2, 2, HEX(0x9FE0FF)); }
        if (e == E_FREEZE) gfx_frame(cx - 8, cy - 8, 16, 16, 1, HEX(0x9FE0FF));
        break;
    case E_DELETE: for (int k = -5; k <= 5; k++) { gfx_rect(cx + k, cy + k, 2, 2, C_RED); gfx_rect(cx + k, cy - k, 2, 2, C_RED); } break;
    }
}

static void draw_sidebar(void)
{
    int x = W - SBW;
    gfx_rect(x, TOPY, SBW, H - TOPY, HEX(0x141C2A));
    gfx_rect(x, TOPY, 2, H - TOPY, C_ACCENT);
    const int RH = 24, ROWS = (H - TOPY - 4) / RH;
    if (bar_sel < bar_top) bar_top = bar_sel;
    if (bar_sel >= bar_top + ROWS) bar_top = bar_sel - ROWS + 1;
    for (int i = 0; i < ROWS && bar_top + i < NENTRY; i++)
    {
        int e = bar_top + i, y = TOPY + 3 + i * RH;
        bool s = e == bar_sel, cur = e == tool;
        if (s) gfx_round_rect(x + 4, y, SBW - 8, RH - 2, 5, C_CARD2);
        if (cur) gfx_frame(x + 4, y, SBW - 8, RH - 2, 1, C_YELLOW);
        entry_icon(e, x + 18, y + RH / 2 - 1);
        const char *name = entry_name[e];
        char s2[24];
        if (e == E_FREEZE) { snprintf(s2, sizeof(s2), "Freeze: %s", world_frozen ? "ON" : "off"); name = s2; }
        gfx_text(x + 32, y + 4, name, F_SMALL, e >= E_GRAB ? HEX(0x9FE0FF) : C_WHITE, SBW - 36);
        if (e == E_GRAB - 1 || e == E_FREEZE - 1) gfx_rect(x + 8, y + RH - 1, SBW - 16, 1, C_DIM);
    }
    if (bar_top > 0) gfx_triangle(x + SBW / 2 - 5, TOPY + 3, x + SBW / 2 + 5, TOPY + 3, x + SBW / 2, TOPY - 1, C_WHITE);
    if (bar_top + ROWS < NENTRY) gfx_triangle(x + SBW / 2 - 5, H - 4, x + SBW / 2 + 5, H - 4, x + SBW / 2, H, C_WHITE);
}

static void draw(void)
{
    uint16_t *fb = lcd_framebuffer();
    int sh = shake > 0 ? rnd((int)shake * 2 + 1) - (int)shake : 0;
    uint16_t bg = world_frozen ? HEX(0x26344A) : HEX(0x2A3040), grid = world_frozen ? HEX(0x34506A) : HEX(0x323A4C);
    for (int y = TOPY; y < H; y++)
    {
        uint16_t c = bg;
        if (y >= FLOOR) c = HEX(0x5A5048);
        else if ((y - TOPY) % 20 == 0) c = grid;
        uint16_t *row = fb + y * W;
        for (int x = 0; x < W; x++) row[x] = (x % 20 == 0 && y < FLOOR) ? grid : c;
    }
    gfx_rect(0, FLOOR, W, 2, HEX(0x8A7A68));
    if (boom_r > 0)
    {
        gfx_circle((int)boom_x, (int)boom_y + sh, (int)boom_r, HEX(0xFFB040));
        if (boom_r > 10) gfx_circle((int)boom_x, (int)boom_y + sh, (int)(boom_r * 0.7f), HEX(0xFFF0A0));
    }
    const uint16_t ICE = HEX(0x9FE0FF);
    for (int o = 0; o < MAXOBJ; o++)
    {
        obj_t *b = &ob[o];
        if (!b->on) continue;
        pt_t *p = &pt[b->p0];
        bool fr = b->frozen;
        switch (b->type)
        {
        case O_RAGDOLL:
        {
            bool ko = b->hp <= 0;
            uint16_t skin = fr ? ICE : ko ? HEX(0xA0A0A0) : HEX(0xF0C8A0), shirt = fr ? HEX(0x70B8E0) : ko ? HEX(0x707070) : b->col;
            uint16_t pants = fr ? HEX(0x5898C8) : ko ? HEX(0x505050) : HEX(0x3050A0);
            for (int s = b->s0; s < b->s0 + b->ns; s++)
            {
                if (!st[s].show) continue;
                int li = s - b->s0;
                uint16_t c = li == 0 ? skin : li <= 2 ? shirt : li <= 6 ? (li == 4 || li == 6 ? skin : shirt) : pants;
                thick((int)pt[st[s].a].x, (int)pt[st[s].a].y + sh, (int)pt[st[s].b].x, (int)pt[st[s].b].y + sh, li == 1 || li == 2 ? 4 : 2, c);
            }
            int hx2 = (int)p[0].x, hy2 = (int)p[0].y + sh;
            gfx_circle(hx2, hy2, 7, skin);
            if (ko)
            {
                for (int e = -1; e <= 1; e += 2) { gfx_rect(hx2 + e * 3 - 1, hy2 - 2, 3, 1, 0); gfx_rect(hx2 + e * 3, hy2 - 3, 1, 3, 0); }
                if (!fr)
                    for (int k = 0; k < 3; k++)
                    {
                        float a = millis() / 200.0f + k * 2.1f;
                        gfx_rect(hx2 + (int)(cosf(a) * 10), hy2 - 10 + (int)(sinf(a) * 3), 2, 2, C_YELLOW);
                    }
            }
            else
            {
                gfx_rect(hx2 - 3, hy2 - 2, 2, 2, 0);
                gfx_rect(hx2 + 2, hy2 - 2, 2, 2, 0);
                if (b->ouch > 0 || fr) gfx_circle(hx2, hy2 + 3, 2, 0);
                else gfx_rect(hx2 - 2, hy2 + 3, 5, 1, 0);
                if (set_bars && set_tough < 3)
                {
                    gfx_rect(hx2 - 10, hy2 - 14, 20, 3, HEX(0x101010));
                    gfx_rect(hx2 - 10, hy2 - 14, (int)(20 * b->hp / 100), 3, b->hp > 50 ? C_GREEN : b->hp > 25 ? C_ORANGE : C_RED);
                }
            }
        } break;
        case O_BOX: case O_BRICK:
        {
            int x[4], y[4];
            for (int i = 0; i < 4; i++) { x[i] = (int)p[i].x; y[i] = (int)p[i].y + sh; }
            uint16_t c = fr ? ICE : b->col, edge = b->type == O_BRICK ? HEX(0x6A2418) : HEX(0x7A5028);
            gfx_triangle(x[0], y[0], x[1], y[1], x[2], y[2], c);
            gfx_triangle(x[0], y[0], x[2], y[2], x[3], y[3], c);
            for (int i = 0; i < 4; i++) thick(x[i], y[i], x[(i + 1) % 4], y[(i + 1) % 4], 1, fr ? C_WHITE : edge);
            if (b->type == O_BOX) { thick(x[0], y[0], x[2], y[2], 1, HEX(0x9A6A38)); thick(x[1], y[1], x[3], y[3], 1, HEX(0x9A6A38)); }
            else thick((x[0] + x[3]) / 2, (y[0] + y[3]) / 2, (x[1] + x[2]) / 2, (y[1] + y[2]) / 2, 0, edge);
        } break;
        case O_PLANK:
            for (int s = b->s0; s < b->s0 + b->ns; s++)
                if (st[s].show) thick((int)pt[st[s].a].x, (int)pt[st[s].a].y + sh, (int)pt[st[s].b].x, (int)pt[st[s].b].y + sh, 3, fr ? ICE : b->col);
            break;
        case O_BALLOON:
        {
            int x = (int)p[0].x, y = (int)p[0].y + sh;
            thick(x, y + 10, (int)p[1].x, (int)p[1].y + sh, 0, C_WHITE);
            thick((int)p[1].x, (int)p[1].y + sh, (int)p[2].x, (int)p[2].y + sh, 0, C_WHITE);
            gfx_circle(x, y, 10, fr ? ICE : b->col);
            gfx_triangle(x - 3, y + 12, x + 3, y + 12, x, y + 8, fr ? ICE : b->col);
            gfx_circle(x - 3, y - 4, 2, C_WHITE);
        } break;
        default:
        {
            int x = (int)p->x, y = (int)p->y + sh, r = (int)p->r;
            if (b->type == O_BALL) { gfx_circle(x, y, r, fr ? ICE : b->col); gfx_circle(x - r / 3, y - r / 3, r / 3, C_WHITE); }
            else if (b->type == O_DUCK)
            {
                uint16_t yc = fr ? ICE : HEX(0xFFE040);
                gfx_circle(x, y + 1, r, yc);
                gfx_circle(x + 3, y - r + 2, r * 2 / 3, yc);
                gfx_rect(x + 6, y - r + 2, 6, 3, HEX(0xFF8C20));
                gfx_rect(x + 4, y - r, 2, 2, 0);
            }
            else if (b->type == O_MELON)
            {
                gfx_circle(x, y, r, fr ? ICE : HEX(0x2E8A3A));
                for (int k = -1; k <= 1; k++) gfx_rect(x + k * 5 - 1, y - r + 3, 2, r * 2 - 6, fr ? C_WHITE : HEX(0x1A5A24));
                gfx_circle(x - 4, y - 5, 2, HEX(0x70C070));
            }
            else
            {
                gfx_circle(x, y, r, fr ? ICE : HEX(0x202024));
                gfx_circle(x - 3, y - 3, 2, HEX(0x606068));
                gfx_rect(x - 1, y - r - 4, 2, 4, HEX(0x8A7A68));
                if (!fr && (int)(b->timer * 8) % 2) gfx_circle(x, y - r - 5, 2, C_YELLOW);
                char s[4];
                snprintf(s, sizeof(s), "%d", (int)ceilf(b->timer));
                gfx_text_center(x, y - 6, s, F_BOLD_S, C_RED);
            }
        } break;
        }
    }
    for (int i = 0; i < MAXPAR; i++)
        if (par[i].life > 0) gfx_rect((int)par[i].x, (int)par[i].y + sh, 3, 3, par[i].c);
    if (bar_open) draw_sidebar();
    else
    {
        // the tab that opens the side bar
        gfx_round_rect(W - 12, H / 2 - 22, 16, 44, 5, C_ACCENT);
        gfx_triangle(W - 4, H / 2 - 5, W - 4, H / 2 + 5, W - 9, H / 2, C_SEL_TEXT);
    }
    // the hand
    int ix = (int)hx, iy = (int)hy;
    uint16_t hc = grab >= 0 ? C_YELLOW : C_WHITE;
    gfx_circle(ix, iy, 5, 0);
    gfx_circle(ix, iy, 4, hc);
    gfx_rect(ix - 9, iy, 4, 1, hc); gfx_rect(ix + 6, iy, 4, 1, hc); gfx_rect(ix, iy - 9, 1, 4, hc); gfx_rect(ix, iy + 6, 1, 4, hc);
    // top line
    gfx_rect(0, 0, W, TOPY, C_HEADER);
    entry_icon(tool, 12, 11);
    gfx_text(24, 3, entry_name[tool], F_BOLD_S, C_ACCENT, 0);
    int x = 30 + gfx_text_width(entry_name[tool], F_BOLD_S);
    if (world_frozen) { gfx_text(x, 3, "FROZEN", F_BOLD_S, HEX(0x9FE0FF), 0); x += 56; }
    if (use_tilt) gfx_text(x, 4, "shake me!", F_SMALL, C_YELLOW, 0);
    const char *help = "D: things  B: freeze";
    gfx_text(W - 6 - gfx_text_width(help, F_SMALL), 4, help, F_SMALL, C_DIM, 0);
}

// ---------------------------------------------------------------- settings

static void load_settings(void)
{
    set_grav = score_load("rd_grav", 2) & 3;
    set_speed = score_load("rd_speed", 1) % 3;
    set_bounce = score_load("rd_bounce", 1) % 3;
    set_tough = score_load("rd_tough", 1) & 3;
    set_bars = score_load("rd_bars", 1) & 1;
    set_shake = score_load("rd_shake", 1) % 3;
    set_tiltg = score_load("rd_tiltg", 1) & 1;
}

static void settings_screen(void)
{
    int sel = 0;
    const int N = 8;
    while (1)
    {
        const char *names[8] = {"Gravity", "Speed", "Bounce", "Toughness", "Health bars", "Shake power", "Tilt = gravity", "Done"};
        const char *vals[8] = {grav_names[set_grav], speed_names[set_speed], bounce_names[set_bounce], tough_names[set_tough],
                               onoff[set_bars], shake_names[set_shake], onoff[set_tiltg], ""};
        gfx_clear(C_BG);
        gfx_rect(0, 0, W, 26, C_HEADER);
        gfx_text(10, 5, "SETTINGS", F_BOLD, C_ACCENT, 0);
        for (int i = 0; i < N; i++)
        {
            int y = 32 + i * 24;
            bool s = i == sel;
            bool dim = (i == 5 || i == 6) && !use_tilt;
            gfx_round_rect(8, y, W - 16, 21, 6, s ? C_WHITE : C_CARD);
            uint16_t tc = s ? C_SEL_TEXT : dim ? C_DIM : C_WHITE;
            gfx_text(18, y + 3, names[i], F_NORMAL, tc, 0);
            if (vals[i][0])
            {
                char v[32];
                snprintf(v, sizeof(v), "< %s >", vals[i]);
                gfx_text(W - 18 - gfx_text_width(v, F_BOLD_S), y + 4, v, F_BOLD_S, s ? C_SEL_TEXT : C_YELLOW, 0);
            }
        }
        gfx_text_center(W / 2, 226, use_tilt ? "Left/Right: change   B: done" : "Shake + tilt need the motion sensor", F_SMALL, C_DIM);
        lcd_flush();
        input_event_t ev = game_input();
        int tx, ty;
        int dir = 0;
        if (touch_enabled() && touch_tap(&tx, &ty))
        {
            int i = (ty - 32) / 24;
            if (ty >= 32 && i < N) { sel = i; dir = tx > W / 2 ? 1 : -1; if (i == N - 1) break; }
        }
        if (ev == EV_UP) sel = (sel + N - 1) % N;
        else if (ev == EV_DOWN) sel = (sel + 1) % N;
        else if (ev == EV_LEFT) dir = -1;
        else if (ev == EV_RIGHT || ev == EV_SELECT) dir = 1;
        else if (ev == EV_STOP) break;
        if (ev == EV_SELECT && sel == N - 1) break;
        if (dir)
        {
            switch (sel)
            {
            case 0: set_grav = (set_grav + 4 + dir) % 4; break;
            case 1: set_speed = (set_speed + 3 + dir) % 3; break;
            case 2: set_bounce = (set_bounce + 3 + dir) % 3; break;
            case 3: set_tough = (set_tough + 4 + dir) % 4; break;
            case 4: set_bars = !set_bars; break;
            case 5: set_shake = (set_shake + 3 + dir) % 3; break;
            case 6: set_tiltg = !set_tiltg; break;
            }
            SFX_MOVE();
        }
        if (ev == EV_NONE) vTaskDelay(pdMS_TO_TICKS(10));
    }
    score_save("rd_grav", set_grav); score_save("rd_speed", set_speed); score_save("rd_bounce", set_bounce);
    score_save("rd_tough", set_tough); score_save("rd_bars", set_bars); score_save("rd_shake", set_shake); score_save("rd_tiltg", set_tiltg);
}

// ---------------------------------------------------------------- the game

static bool key(gpio_num_t p) { return input_pin(p); }

static int nearest_pt(float x, float y, float maxd)
{
    int best = -1;
    float bd = maxd * maxd;
    for (int i = 0; i < npt; i++)
    {
        float dx = pt[i].x - x, dy = pt[i].y - y, d = dx * dx + dy * dy;
        if (d < bd) { bd = d; best = i; }
    }
    return best;
}

static void use_tool_press(void)
{
    static const int spawn_type[E_RANDOM] = {O_RAGDOLL, O_BOX, O_BRICK, O_PLANK, O_BALL, O_DUCK, O_MELON, O_BALLOON, O_BOMB};
    if (tool < E_RANDOM) { spawn(spawn_type[tool], hx, hy); return; }
    switch (tool)
    {
    case E_RANDOM: spawn(spawn_type[rnd(E_RANDOM)], hx, hy); break;
    case E_GRAB: grab = nearest_pt(hx, hy, 22); if (grab >= 0) fx_playv(FX_CLICK, 0.6f, 1); break;
    case E_BOOM: explode(hx, hy, 14); break;
    case E_HEAL:
    {
        int p = nearest_pt(hx, hy, 30);
        if (p >= 0 && ob[pt[p].obj].type == O_RAGDOLL) { ob[pt[p].obj].hp = 100; fx_play(FX_DING); particles(hx, hy, C_GREEN, 10, 120); }
        else fx_play(FX_BAD);
    } break;
    case E_ICE:
    {
        int p = nearest_pt(hx, hy, 30);
        if (p >= 0) { obj_t *b = &ob[pt[p].obj]; b->frozen = !b->frozen; fx_play(b->frozen ? FX_ZAP : FX_SPLASH); particles(hx, hy, HEX(0x9FE0FF), 10, 120); }
        else fx_play(FX_BAD);
    } break;
    case E_DELETE:
    {
        int p = nearest_pt(hx, hy, 30);
        if (p >= 0) { particles(pt[p].x, pt[p].y, C_WHITE, 8, 120); remove_obj(pt[p].obj); fx_play(FX_SWOOSH); }
        else fx_play(FX_BAD);
    } break;
    }
}

static void pick_entry(int e)
{
    if (e == E_FREEZE) { world_frozen = !world_frozen; fx_play(world_frozen ? FX_ZAP : FX_SPLASH); return; }
    tool = e;
    bar_open = false;
    grab = -1;
    fx_play(FX_CLICK);
}

void game_ragdoll(void)
{
    int ctl = control_choose("RAGDOLL LAB", "ragdoll", "shake the box, tilt it", "no shaking");
    if (ctl < 0) return;
    use_tilt = ctl == 1 && mpu_ready();
    load_settings();
    npt = nst = 0;
    memset(ob, 0, sizeof(ob));
    memset(par, 0, sizeof(par));
    tool = E_RAGDOLL;
    world_frozen = false;
    bar_open = false;
    spawn(O_RAGDOLL, 90, FLOOR - 30);
    spawn(O_BOX, 180, FLOOR - 30);
    spawn(O_MELON, 230, 80);
    spawn(O_BALLOON, 140, 90);
    fx_start();
    if (use_tilt) { float a, b2; mpu_motion(&a, &b2); mpu_shaken(); }
    bool pa_prev = true, p3_prev = true, pst_prev = true, pse_prev = true, pb_prev = true, touch_prev = false;
    int dir_prev = 0;
    int64_t last = millis();
    while (1)
    {
        int64_t now = millis();
        float dt = (now - last) / 1000.0f;
        last = now;
        if (dt > 0.04f) dt = 0.04f;
        input_event_t ev = input_poll();
        if (ev == EV_EXIT) { fx_stop(); exit_to_bootmenu(); }
        bool ka = key(PIN_BTN_A) || key(PIN_JOY_SW), kb = key(PIN_BTN_B), k3 = key(PIN_BTN_STOP);
        bool kst = key(PIN_BTN_START), kse = key(PIN_BTN_SELECT);
        if (kst && !pst_prev)
        {
            fx_stop();
            static const char *a[] = {"Resume", "Settings", "More..."};
            int r = ui_ask("Ragdoll Lab", NULL, a, 3);
            if (r == 1) settings_screen();
            else if (r == 2)
            {
                static const char *a2[] = {"Clear everything", "Quit", "Back"};
                int r2 = ui_ask("Ragdoll Lab", NULL, a2, 3);
                if (r2 == 0) { npt = nst = 0; memset(ob, 0, sizeof(ob)); grab = -1; }
                else if (r2 == 1) break;
            }
            fx_start();
            if (use_tilt) { float a3, b3; mpu_motion(&a3, &b3); }
            last = millis();
            pst_prev = true; pa_prev = true; p3_prev = true; pb_prev = true;
            continue;
        }
        if (kse && !pse_prev) { bar_open = !bar_open; bar_sel = tool; fx_play(FX_SWOOSH); grab = -1; }
        if (kb && !pb_prev) pick_entry(E_FREEZE);
        int jx = input_joy_x(), jy = input_stick_y();
        bool press = ka && !pa_prev, held = ka;
        if (bar_open)
        {
            // the stick moves through the side bar
            int dir = jy < -60 ? -1 : jy > 60 ? 1 : 0;
            if (dir && dir != dir_prev) { bar_sel = (bar_sel + NENTRY + dir) % NENTRY; fx_playv(FX_CLICK, 0.4f, 1.3f); }
            dir_prev = dir;
            if (press) pick_entry(bar_sel);
            if (jx < -60) bar_open = false;
            press = held = false;
        }
        else
        {
            hx += jx / 100.0f * 260 * dt;
            hy += jy / 100.0f * 260 * dt;
        }
        if (touch_enabled())
        {
            int tx, ty;
            bool down = touch_read(&tx, &ty);
            if (down && !touch_prev && !bar_open && tx >= W - 14 && abs(ty - H / 2) < 26) { bar_open = true; bar_sel = tool; fx_play(FX_SWOOSH); }
            else if (down && bar_open && tx >= W - SBW)
            {
                if (!touch_prev)
                {
                    int i = (ty - TOPY - 3) / 24;
                    if (ty > TOPY && bar_top + i < NENTRY) pick_entry(bar_top + i);
                }
            }
            else if (down && ty > TOPY)
            {
                if (bar_open && !touch_prev) bar_open = false;
                hx = tx; hy = ty;
                held = true;
                if (!touch_prev) press = true;
            }
            touch_prev = down;
        }
        if (hx < 2) hx = 2;
        if (hx > W - 3) hx = W - 3;
        if (hy < TOPY + 2) hy = TOPY + 2;
        if (hy > FLOOR - 1) hy = FLOOR - 1;
        if (press) use_tool_press();
        if (!held) grab = -1;
        if (k3 && !p3_prev) explode(hx, hy, 14);
        pa_prev = ka; p3_prev = k3; pst_prev = kst; pse_prev = kse; pb_prev = kb;

        // the motion sensor: tilt = which way things fall, shake = throw everything around
        if (use_tilt)
        {
            float tx2, ty2, mx, my;
            mpu_tilt(&tx2, &ty2);
            tilt_gx = tx2;
            mpu_motion(&mx, &my);
            float k = 0.9f * shake_val[set_shake];
            if (!world_frozen && fabsf(mx) + fabsf(my) > 0.4f) { push_all(mx * k, my * k); if (fabsf(mx) + fabsf(my) > 3) shake = fmaxf(shake, 3); }
            if (mpu_shaken() && !world_frozen)
            {
                push_all((rnd(200) - 100) / 10.0f * shake_val[set_shake], -(rnd(100) + 50) / 10.0f * shake_val[set_shake]);
                shake = 6;
                fx_play(FX_THUD);
            }
        }
        else tilt_gx = 0;

        // physics in small steps
        float sim = world_frozen ? 0 : dt * speed_val[set_speed];
        int steps = set_speed == 2 ? 4 : 3;
        float h = sim / steps;
        if (grab >= 0 && grab < npt && world_frozen)
        {
            pt[grab].x = pt[grab].ox = hx;
            pt[grab].y = pt[grab].oy = hy;
        }
        for (int s = 0; s < steps && sim > 0; s++)
        {
            if (grab >= 0 && grab < npt)
            {
                pt_t *p = &pt[grab];
                p->x += (hx - p->x) * 0.5f;
                p->y += (hy - p->y) * 0.5f;
            }
            physics(h);
        }
        if (thud_cool > 0) thud_cool -= dt;
        if (hurt_cool > 0) hurt_cool -= dt;
        // bombs tick
        for (int o = 0; o < MAXOBJ; o++)
        {
            obj_t *b = &ob[o];
            if (!b->on) continue;
            if (b->ouch > 0) b->ouch -= dt;
            if (b->type == O_BOMB && !b->frozen)
            {
                float old = b->timer;
                b->timer -= sim;
                if ((int)(old * 2) != (int)(b->timer * 2)) fx_playv(FX_CLICK, 0.5f, 1.5f);
                if (b->timer <= 0)
                {
                    float x = pt[b->p0].x, y = pt[b->p0].y;
                    remove_obj(o);
                    explode(x, y, 18);
                    o = -1;   // the list changed: start again
                }
            }
        }
        for (int i = 0; i < MAXPAR; i++)
            if (par[i].life > 0) { par[i].life -= dt; par[i].x += par[i].vx * dt; par[i].y += par[i].vy * dt; par[i].vy += 600 * dt; if (par[i].y > FLOOR - 2) { par[i].y = FLOOR - 2; par[i].vy *= -0.3f; par[i].vx *= 0.6f; } }
        if (boom_r > 0) { boom_r += dt * 300; if (boom_r > 70) boom_r = 0; }
        if (shake > 0) { shake -= dt * 25; if (shake < 0) shake = 0; }
        draw();
        lcd_flush();
        vTaskDelay(1);
    }
    fx_stop();
}
