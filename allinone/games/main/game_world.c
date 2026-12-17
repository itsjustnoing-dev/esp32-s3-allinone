// Block World: a 2D block sandbox. Dig, collect blocks, build, craft, light torches, blow up TNT.
// The world is made new from a random number (hills, caves, ores, trees, lakes) and saved on the SD card.
//
//   Stick left/right: walk     Stick up: jump / swim     Hold B + stick: move the cursor
//   A (hold): dig              GPIO3: place a block       SELECT: next block    START: menu (craft, save)
//   Touch: tap a block = dig it, tap air = place, tap the bar = choose
#include "games.h"
#include "fx.h"
#include "ui.h"
#include "touch.h"
#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <sys/stat.h>

#define W SCREEN_W
#define H SCREEN_H
#define WW 192
#define WH 64
#define TSZ 10
#define SEA 31
#define REACH 4.5f
#define SAVE_DIR SD_MOUNT "/blockworld"
#define SAVE_FILE SAVE_DIR "/world1.dat"
#define TRANSP 0x0120

enum { T_AIR, T_GRASS, T_DIRT, T_STONE, T_LOG, T_LEAVES, T_SAND, T_WATER, T_COAL, T_IRON, T_GOLD, T_DIAMOND,
       T_PLANKS, T_GLASS, T_BRICK, T_TORCH, T_BEDROCK, T_FLOWER, T_TNT, NTILE };
static const char *tname[NTILE] = {"Air", "Grass", "Dirt", "Stone", "Wood", "Leaves", "Sand", "Water", "Coal", "Iron",
                                   "Gold", "Diamond", "Planks", "Glass", "Bricks", "Torch", "Bedrock", "Flower", "TNT"};
static const float hard[NTILE] = {0, 0.35f, 0.3f, 0.9f, 0.6f, 0.15f, 0.3f, 0, 1.1f, 1.3f, 1.4f, 1.8f,
                                  0.5f, 0.2f, 0.9f, 0.05f, -1, 0.05f, 0.1f};
static bool tsolid(int t) { return t && t != T_WATER && t != T_TORCH && t != T_FLOWER; }

static uint8_t *world;
static uint8_t surf[WW];
static int inv[NTILE];
static float px, py, pvx, pvy, fall_from;
static bool face_right = true, on_ground, in_water;
static int cur_dx = 1, cur_dy = 0, sel_item = T_DIRT;
static float tod, step_t, mine_t, dig_snd, walk_ph;
static int day = 1, mine_x = -1, mine_y = -1;
static uint32_t seed;
static float shake;

#define MAXT 12
static int tnt_x[MAXT], tnt_y[MAXT];
static float tnt_t[MAXT];

typedef struct { float x, y, vx, vy, life; uint16_t c; } bit_t;
#define MAXB 80
static EXT_RAM_BSS_ATTR bit_t bits[MAXB];

static uint16_t *tex;     // [NTILE][4 light levels][100]
static uint16_t *wall;    // cave back wall [4][100]

static inline uint8_t at(int x, int y)
{
    if (x < 0 || x >= WW || y >= WH) return T_BEDROCK;
    if (y < 0) return T_AIR;
    return world[y * WW + x];
}
static inline void set(int x, int y, int t) { if (x >= 0 && x < WW && y >= 0 && y < WH) world[y * WW + x] = t; }

static uint32_t rs;
static int rr(int n) { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return (int)(rs % (uint32_t)n); }
static uint32_t hsh(uint32_t x) { x ^= x >> 16; x *= 0x7feb352d; x ^= x >> 15; x *= 0x846ca68b; x ^= x >> 16; return x; }

static uint16_t rgbc(int r, int g, int b)
{
    r = r < 0 ? 0 : r > 255 ? 255 : r; g = g < 0 ? 0 : g > 255 ? 255 : g; b = b < 0 ? 0 : b > 255 ? 255 : b;
    return RGB(r, g, b);
}

// ---------------------------------------------------------------- textures

static void tile_px(int t, int x, int y, int *r, int *g, int *b)
{
    int n = (int)(hsh(t * 1000 + y * 10 + x) % 30) - 15;
    *r = *g = *b = -1;   // -1 = see-through
    switch (t)
    {
    case T_GRASS:
        if (y < 3 || (y == 3 && (x * 7) % 3 == 0)) { *r = 70 + n; *g = 170 + n; *b = 60 + n / 2; break; }
        /* fall through */
    case T_DIRT: *r = 134 + n; *g = 92 + n; *b = 60 + n / 2; if (hsh(x * 31 + y * 7 + 3) % 9 == 0) { *r -= 30; *g -= 24; *b -= 18; } break;
    case T_STONE: *r = *g = *b = 128 + n; if (hsh(x / 3 * 17 + y / 3 * 91) % 4 == 0) { *r -= 18; *g -= 18; *b -= 14; } break;
    case T_LOG: *r = 110 + n; *g = 78 + n; *b = 44 + n / 2; if (x % 3 == 0) { *r -= 30; *g -= 24; *b -= 14; } break;
    case T_LEAVES: *r = 48 + n; *g = 130 + n; *b = 44 + n / 2; if (hsh(x * 13 + y * 29) % 5 == 0) { *r = 30; *g = 84; *b = 30; } break;
    case T_SAND: *r = 226 + n / 2; *g = 210 + n / 2; *b = 150 + n / 2; break;
    case T_WATER: *r = 40; *g = 100 + n / 3; *b = 210 + n / 3; if (y == 0) { *r = 120; *g = 180; *b = 255; } break;
    case T_COAL: case T_IRON: case T_GOLD: case T_DIAMOND:
    {
        *r = *g = *b = 128 + n;
        uint32_t h2 = hsh(x * 57 + y * 111 + t);
        bool spot = (h2 % 4 == 0) && x > 0 && x < 9 && y > 0 && y < 9;
        if (spot)
        {
            if (t == T_COAL) { *r = *g = *b = 34; }
            else if (t == T_IRON) { *r = 216; *g = 170; *b = 130; }
            else if (t == T_GOLD) { *r = 250; *g = 214; *b = 60; }
            else { *r = 90; *g = 236; *b = 230; }
        }
    } break;
    case T_PLANKS: *r = 190 + n / 2; *g = 146 + n / 2; *b = 88 + n / 2; if (y % 5 == 4 || (x == (y / 5 ? 6 : 2))) { *r -= 50; *g -= 40; *b -= 26; } break;
    case T_GLASS: if (x == 0 || y == 0 || x == 9 || y == 9 || (x == y && x > 2 && x < 6)) { *r = 200; *g = 236; *b = 250; } break;
    case T_BRICK: *r = 168 + n; *g = 70 + n / 2; *b = 56 + n / 2; if (y % 5 == 4 || (x + (y / 5) * 5) % 10 == 0) { *r = 200; *g = 190; *b = 180; } break;
    case T_TORCH:
        if (x >= 4 && x <= 5 && y >= 4) { *r = 120; *g = 84; *b = 46; }
        else if (x >= 3 && x <= 6 && y >= 1 && y <= 3) { *r = 255; *g = y == 1 ? 250 : 180; *b = 60; }
        break;
    case T_BEDROCK: *r = *g = *b = 50 + n; if (hsh(x * 3 + y * 17) % 3 == 0) { *r = *g = *b = 28; } break;
    case T_FLOWER:
        if (x == 5 && y >= 4) { *r = 50; *g = 140; *b = 50; }
        else if (y >= 1 && y <= 3 && x >= 4 && x <= 6) { *r = 230; *g = 50; *b = 60; if (x == 5 && y == 2) { *r = 255; *g = 220; *b = 60; } }
        else if (y == 6 && x == 6) { *r = 50; *g = 140; *b = 50; }
        break;
    case T_TNT:
        *r = 210 + n / 2; *g = 40; *b = 40;
        if (y >= 3 && y <= 6) { *r = 235; *g = 235; *b = 225; if (y >= 4 && y <= 5 && x % 3 == 1) { *r = *g = *b = 30; } }
        break;
    }
}

static const float light_f[4] = {0.22f, 0.45f, 0.72f, 1.0f};

static bool make_tex(void)
{
    if (tex) return true;
    tex = heap_caps_malloc(NTILE * 4 * 100 * 2, MALLOC_CAP_SPIRAM);
    wall = heap_caps_malloc(4 * 100 * 2, MALLOC_CAP_SPIRAM);
    if (!tex || !wall) return false;
    for (int t = 0; t < NTILE; t++)
        for (int i = 0; i < 100; i++)
        {
            int r, g, b;
            tile_px(t, i % 10, i / 10, &r, &g, &b);
            for (int l = 0; l < 4; l++)
                tex[(t * 4 + l) * 100 + i] = r < 0 ? TRANSP : rgbc((int)(r * light_f[l]), (int)(g * light_f[l]), (int)(b * light_f[l]));
        }
    for (int i = 0; i < 100; i++)
    {
        int r, g, b;
        tile_px(T_STONE, i % 10, i / 10, &r, &g, &b);
        for (int l = 0; l < 4; l++)
            wall[l * 100 + i] = rgbc((int)(r * 0.42f * light_f[l]), (int)(g * 0.38f * light_f[l]), (int)(b * 0.36f * light_f[l]));
    }
    return true;
}

// ---------------------------------------------------------------- making a world

static void carve(int cx, int cy, int r)
{
    for (int y = cy - r; y <= cy + r; y++)
        for (int x = cx - r; x <= cx + r; x++)
            if ((x - cx) * (x - cx) + (y - cy) * (y - cy) <= r * r + 1 && at(x, y) != T_BEDROCK && y > surf[x < 0 ? 0 : x >= WW ? WW - 1 : x] + 2)
                set(x, y, T_AIR);
}

static void vein(int t, int cx, int cy, int n)
{
    for (int i = 0; i < n; i++)
    {
        if (at(cx, cy) == T_STONE) set(cx, cy, t);
        cx += rr(3) - 1;
        cy += rr(3) - 1;
    }
}

static void generate(uint32_t s)
{
    seed = s;
    rs = s | 1;
    float ph[4];
    for (int i = 0; i < 4; i++) ph[i] = rr(6283) / 1000.0f;
    for (int x = 0; x < WW; x++)
    {
        float h = 27 + 7 * sinf(x * 0.045f + ph[0]) + 3.5f * sinf(x * 0.12f + ph[1]) + 1.6f * sinf(x * 0.29f + ph[2]) + 4 * sinf(x * 0.017f + ph[3]);
        int hi = (int)h;
        surf[x] = hi < 10 ? 10 : hi > 44 ? 44 : hi;
    }
    for (int y = 0; y < WH; y++)
        for (int x = 0; x < WW; x++)
        {
            int t;
            if (y >= WH - 1 || (y >= WH - 3 && rr(2))) t = T_BEDROCK;
            else if (y < surf[x]) t = y >= SEA ? T_WATER : T_AIR;
            else if (y == surf[x]) t = surf[x] >= SEA ? T_SAND : T_GRASS;
            else if (y < surf[x] + 4) t = surf[x] >= SEA - 1 && y < surf[x] + 3 ? T_SAND : T_DIRT;
            else t = T_STONE;
            world[y * WW + x] = t;
        }
    // beaches next to the water
    for (int x = 0; x < WW; x++)
        if (at(x, surf[x]) == T_GRASS)
            for (int k = -3; k <= 3; k++)
                if (x + k >= 0 && x + k < WW && at(x + k, SEA) == T_WATER && surf[x] >= SEA - 3) { set(x, surf[x], T_SAND); set(x, surf[x] + 1, T_SAND); break; }
    // caves: worms that eat through the stone
    for (int c = 0; c < 26; c++)
    {
        float cx = rr(WW), cy = surf[(int)cx] + 6 + rr(WH - 16 - surf[(int)cx] > 1 ? WH - 16 - surf[(int)cx] : 1);
        float a = rr(628) / 100.0f;
        int len = 30 + rr(90);
        for (int i = 0; i < len; i++)
        {
            carve((int)cx, (int)cy, 1 + (rr(5) == 0));
            a += (rr(100) - 50) / 140.0f;
            cx += cosf(a);
            cy += sinf(a) * 0.6f;
            if (cx < 1 || cx >= WW - 1 || cy < 8 || cy >= WH - 3) break;
        }
    }
    // ores: deeper = rarer and better
    for (int i = 0; i < 70; i++) { int x = rr(WW), y = surf[x] + 5 + rr(20); vein(T_COAL, x, y, 4 + rr(5)); }
    for (int i = 0; i < 40; i++) { int x = rr(WW), y = surf[x] + 12 + rr(20); vein(T_IRON, x, y, 3 + rr(4)); }
    for (int i = 0; i < 18; i++) { int x = rr(WW), y = WH - 18 + rr(12); vein(T_GOLD, x, y, 2 + rr(4)); }
    for (int i = 0; i < 10; i++) { int x = rr(WW), y = WH - 10 + rr(6); vein(T_DIAMOND, x, y, 1 + rr(3)); }
    // trees and flowers
    int last = -10;
    for (int x = 3; x < WW - 3; x++)
    {
        int s0 = surf[x];
        if (at(x, s0) != T_GRASS) continue;
        if (x - last > 4 && rr(100) < 14)
        {
            int th = 4 + rr(2);
            for (int k = 1; k <= th; k++) set(x, s0 - k, T_LOG);
            for (int ly = -2; ly <= 2; ly++)
                for (int lx = -2; lx <= 2; lx++)
                    if (abs(lx) + abs(ly) < 4 && at(x + lx, s0 - th - 1 + ly) == T_AIR) set(x + lx, s0 - th - 1 + ly, T_LEAVES);
            last = x;
        }
        else if (rr(100) < 9 && at(x, s0 - 1) == T_AIR) set(x, s0 - 1, T_FLOWER);
    }
    memset(inv, 0, sizeof(inv));
    inv[T_TORCH] = 6;
    px = WW / 2 + 0.5f;
    py = 0;
    for (int y = 0; y < WH; y++) if (tsolid(at((int)px, y)) || at((int)px, y) == T_WATER) { py = y; break; }
    pvx = pvy = 0;
    tod = 0.05f;
    day = 1;
    sel_item = T_TORCH;
    memset(tnt_t, 0, sizeof(tnt_t));
}

// ---------------------------------------------------------------- saving

static bool save_world(void)
{
    if (!sd_mount()) return false;
    mkdir(SAVE_DIR, 0775);
    FILE *f = fopen(SAVE_FILE, "wb");
    if (!f) return false;
    fwrite("BW01", 1, 4, f);
    fwrite(&seed, 4, 1, f);
    fwrite(&px, 4, 1, f); fwrite(&py, 4, 1, f); fwrite(&tod, 4, 1, f); fwrite(&day, 4, 1, f);
    fwrite(inv, sizeof(inv), 1, f);
    fwrite(surf, WW, 1, f);
    bool ok = fwrite(world, WW * WH, 1, f) == 1;
    fclose(f);
    return ok;
}

static bool load_world(void)
{
    FILE *f = fopen(SAVE_FILE, "rb");
    if (!f) return false;
    char m[4];
    bool ok = fread(m, 1, 4, f) == 4 && !memcmp(m, "BW01", 4);
    ok = ok && fread(&seed, 4, 1, f) && fread(&px, 4, 1, f) && fread(&py, 4, 1, f) && fread(&tod, 4, 1, f) && fread(&day, 4, 1, f);
    ok = ok && fread(inv, sizeof(inv), 1, f) && fread(surf, WW, 1, f) && fread(world, WW * WH, 1, f);
    fclose(f);
    pvx = pvy = 0;
    memset(tnt_t, 0, sizeof(tnt_t));
    return ok;
}

// ---------------------------------------------------------------- physics

static bool box_hits(float x, float y)
{
    int x0 = (int)floorf(x - 0.33f), x1 = (int)floorf(x + 0.33f);
    int y0 = (int)floorf(y - 1.75f), y1 = (int)floorf(y - 0.001f);
    for (int yy = y0; yy <= y1; yy++)
        for (int xx = x0; xx <= x1; xx++)
            if (tsolid(at(xx, yy))) return true;
    return false;
}

static void debris(int tx, int ty, int t)
{
    uint16_t c = tex[(t * 4 + 3) * 100 + 55];
    if (c == TRANSP) c = tex[(t * 4 + 3) * 100 + 25];
    for (int k = 0; k < 7; k++)
    {
        int i = 0;
        while (i < MAXB && bits[i].life > 0) i++;
        if (i == MAXB) i = rnd(MAXB);
        bits[i] = (bit_t){tx + 0.5f, ty + 0.5f, (rnd(100) - 50) / 12.0f, -(rnd(100)) / 14.0f, 0.5f + rnd(40) / 100.0f, c == TRANSP ? C_WHITE : c};
    }
}

static void explode(int cx, int cy)
{
    fx_play(FX_BOOM);
    shake = 8;
    for (int y = cy - 3; y <= cy + 3; y++)
        for (int x = cx - 3; x <= cx + 3; x++)
        {
            if ((x - cx) * (x - cx) + (y - cy) * (y - cy) > 10) continue;
            int t = at(x, y);
            if (t == T_BEDROCK || t == T_AIR || t == T_WATER) continue;
            if (t == T_TNT)
            {
                for (int k = 0; k < MAXT; k++) if (tnt_t[k] <= 0) { tnt_x[k] = x; tnt_y[k] = y; tnt_t[k] = 0.4f + rnd(30) / 100.0f; break; }
                continue;
            }
            if (rnd(3) == 0) debris(x, y, t);
            set(x, y, T_AIR);
        }
    float dx = px - (cx + 0.5f), dy = (py - 0.9f) - (cy + 0.5f), d = sqrtf(dx * dx + dy * dy);
    if (d < 5 && d > 0.1f) { pvx += dx / d * 12; pvy += dy / d * 10 - 4; }
}

static void light_tnt(int x, int y)
{
    for (int k = 0; k < MAXT; k++)
        if (tnt_t[k] > 0 && tnt_x[k] == x && tnt_y[k] == y) return;
    for (int k = 0; k < MAXT; k++)
        if (tnt_t[k] <= 0) { tnt_x[k] = x; tnt_y[k] = y; tnt_t[k] = 2.5f; fx_play(FX_SIZZLE); return; }
}

static void cursor_cell(int *cx, int *cy)
{
    *cx = (int)floorf(px) + cur_dx;
    *cy = (int)floorf(py - 1.0f) + cur_dy;
}

static bool in_reach(int cx, int cy)
{
    float dx = cx + 0.5f - px, dy = cy + 0.5f - (py - 1.0f);
    return dx * dx + dy * dy <= REACH * REACH;
}

static void next_item(int dir)
{
    for (int k = 1; k < NTILE; k++)
    {
        int t = (sel_item + dir * k + NTILE * 2) % NTILE;
        if (t != T_AIR && inv[t] > 0) { sel_item = t; fx_play(FX_CLICK); return; }
    }
}

static void place_at(int cx, int cy)
{
    if (!in_reach(cx, cy)) return;
    int t = at(cx, cy);
    if (t != T_AIR && t != T_WATER && t != T_FLOWER) return;
    if (inv[sel_item] <= 0) { next_item(1); if (inv[sel_item] <= 0) { fx_play(FX_BAD); return; } }
    // not inside yourself
    if (tsolid(sel_item))
    {
        float l = cx, r = cx + 1, tp = cy, bt = cy + 1;
        if (px + 0.33f > l && px - 0.33f < r && py > tp && py - 1.75f < bt) { fx_play(FX_BAD); return; }
    }
    // torches and flowers need something to stand on or lean against
    if ((sel_item == T_TORCH || sel_item == T_FLOWER) && !tsolid(at(cx, cy + 1)) && !tsolid(at(cx - 1, cy)) && !tsolid(at(cx + 1, cy))) { fx_play(FX_BAD); return; }
    set(cx, cy, sel_item);
    inv[sel_item]--;
    fx_play(FX_PLACE);
    if (inv[sel_item] <= 0) next_item(1);
}

static int drop_of(int t)
{
    if (t == T_GRASS) return T_DIRT;
    if (t == T_LEAVES) return rnd(4) == 0 ? T_LEAVES : T_AIR;
    if (t == T_GLASS) return T_AIR;
    return t;
}

static void break_at(int cx, int cy)
{
    int t = at(cx, cy);
    set(cx, cy, T_AIR);
    debris(cx, cy, t);
    fx_play(FX_BREAK);
    int d = drop_of(t);
    if (d) { inv[d]++; fx_playv(FX_POP, 0.6f, 1.2f); }
    // things standing on it fall off
    int up = at(cx, cy - 1);
    if (up == T_TORCH || up == T_FLOWER) { set(cx, cy - 1, T_AIR); inv[up]++; }
}

// ---------------------------------------------------------------- crafting

typedef struct { int need1, n1, need2, n2, make, nm; } recipe_t;
static const recipe_t recipes[] = {
    {T_LOG, 1, 0, 0, T_PLANKS, 4},
    {T_COAL, 1, T_PLANKS, 1, T_TORCH, 4},
    {T_SAND, 2, 0, 0, T_GLASS, 1},
    {T_STONE, 2, 0, 0, T_BRICK, 1},
    {T_SAND, 4, T_COAL, 1, T_TNT, 1},
};
#define NREC (int)(sizeof(recipes) / sizeof(recipes[0]))

static bool can_make(const recipe_t *r) { return inv[r->need1] >= r->n1 && (!r->need2 || inv[r->need2] >= r->n2); }

static void icon(int x, int y, int t, int scale)
{
    uint16_t *fb = lcd_framebuffer();
    for (int i = 0; i < 100; i++)
    {
        uint16_t c = tex[(t * 4 + 3) * 100 + i];
        if (c == TRANSP) continue;
        for (int sy = 0; sy < scale; sy++)
            for (int sx = 0; sx < scale; sx++)
            {
                int X = x + (i % 10) * scale + sx, Y = y + (i / 10) * scale + sy;
                if (X >= 0 && X < W && Y >= 0 && Y < H) fb[Y * W + X] = c;
            }
    }
}

static void craft_screen(void)
{
    int sel = 0;
    while (1)
    {
        gfx_clear(C_BG);
        gfx_rect(0, 0, W, 26, C_HEADER);
        gfx_text(10, 5, "CRAFTING", F_BOLD, C_ACCENT, 0);
        for (int i = 0; i < NREC; i++)
        {
            const recipe_t *r = &recipes[i];
            int y = 34 + i * 34;
            bool ok = can_make(r);
            gfx_round_rect(8, y, W - 16, 30, 7, i == sel ? C_WHITE : C_CARD);
            uint16_t tc = i == sel ? C_SEL_TEXT : ok ? C_WHITE : C_DIM;
            char s[40];
            icon(16, y + 5, r->need1, 2);
            snprintf(s, sizeof(s), "%d", r->n1);
            gfx_text(40, y + 7, s, F_BOLD, tc, 0);
            int x = 58;
            if (r->need2)
            {
                gfx_text(x, y + 7, "+", F_BOLD, tc, 0);
                icon(x + 14, y + 5, r->need2, 2);
                snprintf(s, sizeof(s), "%d", r->n2);
                gfx_text(x + 38, y + 7, s, F_BOLD, tc, 0);
                x += 56;
            }
            gfx_text(x + 4, y + 7, "=", F_BOLD, tc, 0);
            icon(x + 20, y + 5, r->make, 2);
            snprintf(s, sizeof(s), "%d %s", r->nm, tname[r->make]);
            gfx_text(x + 46, y + 7, s, F_NORMAL, tc, 0);
        }
        gfx_text_center(W / 2, 222, "Click: make it     B: back", F_SMALL, C_DIM);
        lcd_flush();
        input_event_t ev = game_input();
        int tx, ty;
        if (touch_enabled() && touch_tap(&tx, &ty))
        {
            int i = (ty - 34) / 34;
            if (ty >= 34 && i < NREC) { sel = i; ev = EV_SELECT; }
        }
        if (ev == EV_UP) { sel = (sel + NREC - 1) % NREC; fx_play(FX_CLICK); }
        else if (ev == EV_DOWN) { sel = (sel + 1) % NREC; fx_play(FX_CLICK); }
        else if (ev == EV_SELECT)
        {
            const recipe_t *r = &recipes[sel];
            if (can_make(r))
            {
                inv[r->need1] -= r->n1;
                if (r->need2) inv[r->need2] -= r->n2;
                inv[r->make] += r->nm;
                sel_item = r->make;
                fx_play(FX_DING);
            }
            else fx_play(FX_BAD);
        }
        else if (ev == EV_STOP || ev == EV_SELECT_LONG) return;
        if (ev == EV_NONE) vTaskDelay(pdMS_TO_TICKS(10));
    }
}

// ---------------------------------------------------------------- drawing

static int cam_x, cam_y;

static void draw(int mine_cx, int mine_cy, float mine_frac)
{
    uint16_t *fb = lcd_framebuffer();
    float sunh = sinf(tod * 2 * 3.14159f);                    // > 0: day
    int daylvl = sunh > 0.12f ? 3 : sunh > -0.12f ? 2 : 1;
    // sky colours: day blue, sunset orange, night dark blue
    float k = sunh > 0 ? fminf(1, sunh * 3) : 0;
    float dusk = 1 - fminf(1, fabsf(sunh) * 4);
    int sr = (int)(20 + 90 * k + 120 * dusk), sg = (int)(24 + 150 * k + 40 * dusk), sb = (int)(60 + 180 * k);
    static uint16_t skyrow[H];
    for (int y = 0; y < H; y++)
    {
        float f = 0.75f + 0.35f * y / H;
        skyrow[y] = rgbc((int)(sr * f), (int)(sg * f), (int)(sb * f > 255 ? 255 : sb * f));
    }
    int sh = shake > 0 ? rnd((int)shake * 2 + 1) - (int)shake : 0;
    cam_x = (int)(px * TSZ) - W / 2;
    cam_y = (int)((py - 1) * TSZ) - H / 2 + 10;
    if (cam_x < 0) cam_x = 0;
    if (cam_x > WW * TSZ - W) cam_x = WW * TSZ - W;
    if (cam_y < -60) cam_y = -60;
    if (cam_y > WH * TSZ - H + 30) cam_y = WH * TSZ - H + 30;
    cam_y += sh;
    int tx0 = (int)floorf(cam_x / (float)TSZ), ty0 = (int)floorf(cam_y / (float)TSZ);
    int ox = cam_x - tx0 * TSZ, oy = cam_y - ty0 * TSZ;
    // light: sunlight comes down each column, torches glow around them
    static EXT_RAM_BSS_ATTR uint8_t light[26][34];
    int topy[34];
    for (int c = 0; c < 34; c++)
    {
        int x = tx0 + c, y = 0;
        while (y < WH && !tsolid(at(x, y))) y++;
        topy[c] = y;
    }
    for (int r = 0; r < 26; r++)
        for (int c = 0; c < 34; c++)
        {
            int y = ty0 + r;
            int l = y <= topy[c] ? daylvl : daylvl - 1 - (y - topy[c]) / 2;
            light[r][c] = l < 0 ? 0 : l;
        }
    for (int y = ty0 - 4; y < ty0 + 30; y++)
        for (int x = tx0 - 4; x < tx0 + 38; x++)
            if (at(x, y) == T_TORCH)
                for (int r = y - 4; r <= y + 4; r++)
                    for (int c = x - 4; c <= x + 4; c++)
                    {
                        int rr2 = r - ty0, cc = c - tx0;
                        if (rr2 < 0 || rr2 >= 26 || cc < 0 || cc >= 34) continue;
                        float d = sqrtf((r - y) * (r - y) + (c - x) * (c - x));
                        int l = 3 - (int)(d * 0.75f);
                        if (l > light[rr2][cc]) light[rr2][cc] = l;
                    }
    // the tiles
    for (int r = 0; r < 25; r++)
        for (int c = 0; c < 33; c++)
        {
            int x = tx0 + c, y = ty0 + r;
            int t = at(x, y);
            int sx = c * TSZ - ox, sy = r * TSZ - oy;
            int l = light[r][c];
            bool cave = x >= 0 && x < WW && y > surf[x] + 1;
            const uint16_t *tp = t ? tex + (t * 4 + l) * 100 : NULL;
            for (int yy = 0; yy < TSZ; yy++)
            {
                int Y = sy + yy;
                if (Y < 0 || Y >= H) continue;
                uint16_t *row = fb + Y * W;
                for (int xx = 0; xx < TSZ; xx++)
                {
                    int X = sx + xx;
                    if (X < 0 || X >= W) continue;
                    uint16_t p = tp ? tp[yy * 10 + xx] : TRANSP;
                    if (p == TRANSP)
                    {
                        if (cave) p = wall[l * 100 + yy * 10 + xx];
                        else
                        {
                            p = skyrow[Y];
                            if (daylvl == 1 && y >= 0 && hsh(x * 977 + y * 31 + xx * 7 + yy) % 300 == 0) p = C_WHITE;   // stars
                        }
                    }
                    row[X] = p;
                }
            }
        }
    // sun or moon (only on the sky)
    {
        float a = tod * 2 * 3.14159f;
        int cx = W / 2 - (int)(cosf(a) * 140), cy = 150 - (int)(sinf(a) * 130);
        bool sun = sunh > -0.05f;
        if (!sun) { cx = W / 2 + (int)(cosf(a) * 140); cy = 150 + (int)(sinf(a) * 130); }
        for (int yy = -9; yy <= 9; yy++)
            for (int xx = -9; xx <= 9; xx++)
            {
                if (xx * xx + yy * yy > 81) continue;
                int X = cx + xx, Y = cy + yy;
                if (X < 0 || X >= W || Y < 0 || Y >= H) continue;
                int wx = (X + cam_x) / TSZ, wy = (int)floorf((Y + cam_y) / (float)TSZ);
                if (at(wx, wy) != T_AIR || (wx >= 0 && wx < WW && wy > surf[wx] + 1)) continue;
                fb[Y * W + X] = sun ? HEX(0xFFE680) : HEX(0xE8ECF4);
            }
    }
    // lit TNT blinks
    for (int k2 = 0; k2 < MAXT; k2++)
        if (tnt_t[k2] > 0 && ((int)(tnt_t[k2] * 8) % 2))
            gfx_rect(tnt_x[k2] * TSZ - cam_x, tnt_y[k2] * TSZ - cam_y, TSZ, TSZ, C_WHITE);
    // cracks while digging
    if (mine_frac > 0)
    {
        int sx = mine_cx * TSZ - cam_x, sy = mine_cy * TSZ - cam_y;
        int n = (int)(mine_frac * 8);
        for (int i = 0; i < n; i++)
        {
            uint32_t hv = hsh(i * 13 + 7);
            gfx_rect(sx + hv % 9, sy + (hv >> 8) % 9, 2, 1, HEX(0x101010));
            gfx_rect(sx + (hv >> 16) % 9, sy + (hv >> 4) % 9, 1, 2, HEX(0x101010));
        }
    }
    // bits flying around
    for (int i = 0; i < MAXB; i++)
        if (bits[i].life > 0) gfx_rect((int)(bits[i].x * TSZ) - cam_x, (int)(bits[i].y * TSZ) - cam_y, 2, 2, bits[i].c);
    // the player
    {
        int bx = (int)(px * TSZ) - cam_x, by = (int)(py * TSZ) - cam_y;
        int sw = (int)(sinf(walk_ph) * 3);
        uint16_t skin = HEX(0xE8B890), shirt = HEX(0x30B0C8), pants = HEX(0x3048A0), hair = HEX(0x5A3A20);
        gfx_rect(bx - 3 + sw, by - 6, 3, 6, pants);           // legs
        gfx_rect(bx - sw, by - 6, 3, 6, HEX(0x283C88));
        gfx_rect(bx - 4, by - 13, 8, 7, shirt);               // body
        gfx_rect(bx + (face_right ? 2 : -4) + sw / 2, by - 12, 2, 6, skin);   // arm
        gfx_rect(bx - 4, by - 18, 8, 6, skin);                // head
        gfx_rect(bx - 4, by - 18, 8, 2, hair);
        gfx_rect(bx + (face_right ? 1 : -3), by - 15, 2, 2, HEX(0x203050));    // eye
    }
    // the cursor
    {
        int cx, cy;
        cursor_cell(&cx, &cy);
        bool ok = in_reach(cx, cy) && at(cx, cy) != T_BEDROCK;
        gfx_frame(cx * TSZ - cam_x - 1, cy * TSZ - cam_y - 1, TSZ + 2, TSZ + 2, 1, ok ? C_WHITE : C_RED);
    }
    // the bar with your blocks
    int n = 0, items[NTILE];
    for (int t = 1; t < NTILE; t++) if (inv[t] > 0) items[n++] = t;
    gfx_rect(0, H - 26, W, 26, HEX(0x101820));
    int si = 0;
    for (int i = 0; i < n; i++) if (items[i] == sel_item) si = i;
    int first = si - 5 < 0 ? 0 : si - 5;
    if (first > n - 11 && n >= 11) first = n - 11;
    for (int i = 0; i < 11 && first + i < n; i++)
    {
        int t = items[first + i];
        int x = 4 + i * 29;
        if (t == sel_item) gfx_round_rect(x - 2, H - 25, 28, 24, 4, C_WHITE);
        icon(x + 2, H - 23, t, 2);
        char s[8];
        snprintf(s, sizeof(s), "%d", inv[t]);
        gfx_text(x + 25 - gfx_text_width(s, F_SMALL), H - 14, s, F_SMALL, t == sel_item ? C_SEL_TEXT : C_WHITE, 0);
    }
    if (!n) gfx_text(8, H - 21, "Dig blocks to collect them (hold C)", F_SMALL, C_MUTED, 0);
    // top: day and block name
    char s[40];
    snprintf(s, sizeof(s), "Day %d  %s", day, sunh > 0 ? "" : "(night)");
    gfx_text(5, 3, s, F_BOLD_S, C_WHITE, 0);
    if (inv[sel_item] > 0) gfx_text(W - 6 - gfx_text_width(tname[sel_item], F_BOLD_S), 3, tname[sel_item], F_BOLD_S, C_YELLOW, 0);
}

// ---------------------------------------------------------------- the game

static bool key(gpio_num_t p) { return input_pin(p); }

void game_world(void)
{
    if (!make_tex()) return;
    if (!world) world = heap_caps_malloc(WW * WH, MALLOC_CAP_SPIRAM);
    if (!world) return;
    bool have_sd = sd_mount();
    struct stat st;
    bool has_save = have_sd && stat(SAVE_FILE, &st) == 0;
    int choice = 1;
    gfx_clear(HEX(0x5AA0E0));
    gfx_text_big(W / 2 - gfx_text_width("BLOCK WORLD", F_BOLD), 70, "BLOCK WORLD", F_BOLD, C_WHITE, 2);
    for (int i = 0; i < 32; i++) icon(i * 10, 200, T_GRASS, 1), icon(i * 10, 210, T_DIRT, 1), icon(i * 10, 220, T_DIRT, 1), icon(i * 10, 230, T_STONE, 1);
    lcd_flush();
    if (has_save)
    {
        static const char *a[] = {"Continue", "New world"};
        choice = ui_ask("Block World", "Continue your world or make a new one?", a, 2);
        if (choice < 0) return;
    }
    if (choice == 1)
    {
        ui_message("Making a world...", "hills, caves, trees, ores", C_WHITE);
        generate(esp_random());
    }
    else if (!load_world())
    {
        ui_message("Couldn't load the world", "Making a new one", C_ORANGE);
        vTaskDelay(pdMS_TO_TICKS(1200));
        generate(esp_random());
    }
    fx_start();
    memset(bits, 0, sizeof(bits));
    bool pa_prev = true, p3_prev = true, pst_prev = true, pse_prev = true, touch_prev = false;
    int dir_prev = 0;
    float autosave = 120;
    int64_t last = millis();
    while (1)
    {
        int64_t now = millis();
        float dt = (now - last) / 1000.0f;
        last = now;
        if (dt > 0.05f) dt = 0.05f;
        input_event_t ev = input_poll();
        if (ev == EV_EXIT) { save_world(); fx_stop(); exit_to_bootmenu(); }
        bool ka = key(PIN_BTN_A) || key(PIN_JOY_SW), kb = key(PIN_BTN_B), k3 = key(PIN_BTN_STOP);
        bool kst = key(PIN_BTN_START), kse = key(PIN_BTN_SELECT);
        int jx = input_joy_x(), jy = input_stick_y();

        if (kst && !pst_prev)
        {
            fx_stop();
            static const char *a[] = {"Resume", "Crafting", "Save and quit"};
            int r = ui_ask("Block World", "Saved on the SD card in /blockworld", a, 3);
            if (r == 1) craft_screen();
            else if (r == 2)
            {
                ui_message("Saving...", NULL, C_WHITE);
                if (!save_world()) { ui_message("Couldn't save", "Is the SD card in?", C_RED); vTaskDelay(pdMS_TO_TICKS(1500)); }
                break;
            }
            fx_start();
            last = millis();
            pst_prev = true; pa_prev = true; p3_prev = true;
            continue;
        }
        if (kse && !pse_prev) next_item(1);

        // cursor (hold B + stick) or walking
        int dir = 0;
        if (kb)
        {
            if (jy < -60) dir = 1; else if (jx > 60) dir = 2; else if (jy > 60) dir = 3; else if (jx < -60) dir = 4;
            if (dir && dir != dir_prev)
            {
                int nx = cur_dx + (dir == 2) - (dir == 4), ny = cur_dy + (dir == 3) - (dir == 1);
                if (nx * nx + ny * ny <= 16) { cur_dx = nx; cur_dy = ny; fx_playv(FX_CLICK, 0.5f, 1); }
            }
        }
        dir_prev = dir;
        float want = 0;
        if (!kb)
        {
            want = jx / 100.0f * 5.0f;
            if (want > 0.5f) { if (!face_right) { cur_dx = -cur_dx; } face_right = true; if (cur_dx <= 0) cur_dx = 1; }
            if (want < -0.5f) { if (face_right) { cur_dx = -cur_dx; } face_right = false; if (cur_dx >= 0) cur_dx = -1; }
        }
        int feet = at((int)floorf(px), (int)floorf(py - 0.5f));
        bool was_water = in_water;
        in_water = feet == T_WATER || at((int)floorf(px), (int)floorf(py - 1.2f)) == T_WATER;
        if (in_water && !was_water && pvy > 3) fx_play(FX_SPLASH);
        if (in_water) want *= 0.6f;
        pvx += (want - pvx) * fminf(1, dt * 12);
        if (!kb && jy < -55)
        {
            if (in_water) pvy = -3.2f;
            else if (on_ground) { pvy = -10.5f; on_ground = false; fx_play(FX_JUMP); }
        }
        pvy += (in_water ? 8 : 30) * dt;
        if (in_water && pvy > 2.5f) pvy = 2.5f;
        if (pvy > 20) pvy = 20;
        // move x (step up one block automatically)
        float nx = px + pvx * dt;
        if (!box_hits(nx, py)) px = nx;
        else if (on_ground && !box_hits(nx, py - 1.05f) && !box_hits(px, py - 1.05f)) { py -= 1.05f; px = nx; }
        else pvx = 0;
        if (px < 0.5f) px = 0.5f;
        if (px > WW - 0.5f) px = WW - 0.5f;
        // move y
        float ny = py + pvy * dt;
        bool was_ground = on_ground;
        if (!box_hits(px, ny)) { py = ny; on_ground = false; }
        else
        {
            if (pvy > 0) { py = floorf(ny); on_ground = true; } else py = floorf(ny - 1.75f) + 1 + 1.75f;
            pvy = 0;
        }
        if (!on_ground && was_ground) fall_from = py;
        if (on_ground && !was_ground && py - fall_from > 3) { fx_play(FX_THUD); shake = 2; }
        if (py > WH + 5) { py = 0; }
        if (on_ground && fabsf(pvx) > 0.6f)
        {
            walk_ph += dt * 14;
            step_t -= dt;
            if (step_t <= 0) { step_t = 0.3f; fx_playv(FX_STEP, 0.8f, 0.8f + rnd(40) / 100.0f); }
        }
        // dig (hold A)
        int cx, cy;
        cursor_cell(&cx, &cy);
        float mine_frac = 0;
        int ct = at(cx, cy);
        if (ka && in_reach(cx, cy) && ct != T_AIR && ct != T_WATER && hard[ct] >= 0)
        {
            if (ct == T_TNT) { if (!pa_prev) { light_tnt(cx, cy); } }
            else
            {
                if (cx != mine_x || cy != mine_y) { mine_x = cx; mine_y = cy; mine_t = 0; }
                mine_t += dt;
                dig_snd -= dt;
                if (dig_snd <= 0) { dig_snd = 0.18f; fx_playv(FX_DIG, 1, ct == T_STONE || ct >= T_COAL ? 1.6f : 1.0f); }
                mine_frac = mine_t / hard[ct];
                if (mine_frac >= 1) { break_at(cx, cy); mine_t = 0; mine_frac = 0; }
            }
        }
        else { mine_t = 0; mine_x = -1; }
        if (ka && !pa_prev && ct == T_BEDROCK) fx_play(FX_BAD);
        if (k3 && !p3_prev) place_at(cx, cy);
        // touch
        if (touch_enabled())
        {
            int tx, ty;
            bool down = touch_read(&tx, &ty);
            if (down && !touch_prev)
            {
                if (ty >= H - 26)
                {
                    int n = 0, items[NTILE];
                    for (int t = 1; t < NTILE; t++) if (inv[t] > 0) items[n++] = t;
                    int si = 0;
                    for (int i = 0; i < n; i++) if (items[i] == sel_item) si = i;
                    int first = si - 5 < 0 ? 0 : si - 5;
                    if (first > n - 11 && n >= 11) first = n - 11;
                    int i = (tx - 4) / 29;
                    if (first + i < n) { sel_item = items[first + i]; fx_play(FX_CLICK); }
                }
                else
                {
                    int wx = (tx + cam_x) / TSZ, wy = (int)floorf((ty + cam_y) / (float)TSZ);
                    int t = at(wx, wy);
                    if (in_reach(wx, wy))
                    {
                        if (t == T_TNT) light_tnt(wx, wy);
                        else if (t != T_AIR && t != T_WATER && hard[t] >= 0) break_at(wx, wy);
                        else place_at(wx, wy);
                    }
                    else fx_play(FX_BAD);
                }
            }
            touch_prev = down;
        }
        pa_prev = ka; p3_prev = k3; pst_prev = kst; pse_prev = kse;

        // TNT, bits, time
        for (int k = 0; k < MAXT; k++)
            if (tnt_t[k] > 0)
            {
                tnt_t[k] -= dt;
                if (at(tnt_x[k], tnt_y[k]) != T_TNT) { tnt_t[k] = 0; continue; }
                if (tnt_t[k] <= 0) { set(tnt_x[k], tnt_y[k], T_AIR); explode(tnt_x[k], tnt_y[k]); }
            }
        for (int i = 0; i < MAXB; i++)
            if (bits[i].life > 0) { bits[i].life -= dt; bits[i].x += bits[i].vx * dt; bits[i].y += bits[i].vy * dt; bits[i].vy += 25 * dt; }
        if (shake > 0) { shake -= dt * 25; if (shake < 0) shake = 0; }
        float old = tod;
        tod += dt / 240.0f;                 // a day lasts 4 minutes
        if (tod >= 1) tod -= 1;
        if (old > tod) day++;
        autosave -= dt;
        if (autosave <= 0) { autosave = 120; save_world(); }

        draw(mine_x, mine_y, mine_frac);
        lcd_flush();
        vTaskDelay(1);
    }
    fx_stop();
}
