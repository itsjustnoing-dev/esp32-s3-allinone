// Sand Lab: a box of falling sand, water, fire, lava...
// Every grain is one square of 2x2 pixels in a grid. 30 times a second each square looks at its neighbors: sand falls,
// water also flows sideways, fire climbs and eats wood, plants drink water and grow.
#include "games.h"
#include "theme.h"
#include "touch.h"
#include "fx.h"
#include "ui.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"

#define GW 160
#define GH 102
#define BAR_Y (GH * 2)
enum { E_AIR, E_SAND, E_WATER, E_STONE, E_WOOD, E_FIRE, E_OIL, E_LAVA, E_PLANT, E_POWDER, E_STEAM, E_ICE, E_N };
#define TOOLS 11        // what you can pick: everything except steam (air = the eraser)
static const uint8_t TOOL[TOOLS] = {E_SAND, E_WATER, E_STONE, E_WOOD, E_FIRE, E_OIL, E_LAVA, E_PLANT, E_POWDER, E_ICE, E_AIR};
static const char *const E_NAME[E_N] = {"Eraser", "Sand", "Water", "Stone", "Wood", "Fire", "Oil", "Lava", "Plant", "Powder", "Steam", "Ice"};
static const uint32_t E_RGB[E_N] = {0x0A0C16, 0xE8C468, 0x3A8CF0, 0x7C8494, 0x8A5A30, 0xFF8A20, 0x5A4636, 0xFF4A18, 0x3CB84A, 0x5C5C6C, 0xB8C8DC, 0xA8E4FF};
static const uint8_t HEAVY[E_N] = {0, 9, 5, 99, 99, 0, 4, 6, 99, 8, 1, 99};   // heavier sinks through lighter

static uint8_t *cell, *life;      // what is in a square / how long it still lives (fire, steam) or a random shade
static uint8_t *moved;            // already had its turn this round
static uint32_t seed = 12345;
static inline uint32_t fast_rnd(void) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; }

static inline void put(int i, int e)
{
    cell[i] = e;
    life[i] = e == E_FIRE ? 12 + fast_rnd() % 22 : e == E_STEAM ? 80 + fast_rnd() % 120 : fast_rnd() & 255;
    moved[i] = 1;
}

static inline void swap_cells(int a, int b)
{
    uint8_t c = cell[a], l = life[a];
    cell[a] = cell[b]; life[a] = life[b];
    cell[b] = c; life[b] = l;
    moved[b] = 1;
    if (cell[a]) moved[a] = 1;
}

static inline bool sinks(int from, int to)
{
    int t = cell[to];
    return t == E_AIR || t == E_STEAM || (t != E_FIRE && HEAVY[t] < HEAVY[cell[from]]);
}

static void burst(int cx, int cy, int r)      // powder: bang!
{
    for (int y = cy - r; y <= cy + r; y++)
        for (int x = cx - r; x <= cx + r; x++)
        {
            if (x < 0 || y < 0 || x >= GW || y >= GH || (x - cx) * (x - cx) + (y - cy) * (y - cy) > r * r) continue;
            int i = y * GW + x;
            if (cell[i] != E_STONE || fast_rnd() % 4 == 0) put(i, E_FIRE);
        }
}

static int fire_turn(int i, const int *nb, uint32_t r)     // returns 1 for a bang
{
    for (int q = 0; q < 4; q++)
    {
        int n = nb[q];
        if (n < 0) continue;
        int t = cell[n];
        uint32_t d = r >> 4;
        if (t == E_WATER) { put(n, E_STEAM); put(i, E_AIR); return 0; }
        if (t == E_ICE && r % 5 == 0) put(n, E_WATER);
        if ((t == E_WOOD && d % 22 == 0) || (t == E_PLANT && d % 9 == 0) || (t == E_OIL && d % 4 == 0))
        {
            put(n, E_FIRE);
            life[n] = 40 + r % 40;
        }
        if (t == E_POWDER && d % 3 == 0) { burst(n % GW, n / GW, 5 + (r >> 8) % 4); return 1; }
    }
    if (life[i] < 2) { put(i, E_AIR); return 0; }
    life[i]--;
    if (nb[1] >= 0 && r % 3)                               // flames climb
    {
        int to = nb[1] + (int)((r >> 6) % 3) - 1;
        if (to >= 0 && cell[to] == E_AIR) swap_cells(i, to);
    }
    return 0;
}

static bool lava_turn(int i, const int *nb, uint32_t r)    // true = it became something else
{
    for (int q = 0; q < 4; q++)
    {
        int n = nb[q];
        if (n < 0) continue;
        int t = cell[n];
        if (t == E_WATER) { put(n, E_STEAM); put(i, E_STONE); return true; }
        if (t == E_ICE) put(n, E_WATER);
        if ((t == E_WOOD || t == E_PLANT || t == E_OIL || t == E_POWDER) && r % 6 == 0) put(n, E_FIRE);
        if (t == E_SAND && r % 300 == 0) put(n, E_LAVA);
    }
    return false;
}

static void flow(int i, int x, int dn, int side, int far)  // water, oil, lava
{
    if (dn >= 0 && sinks(i, dn)) { swap_cells(i, dn); return; }
    if (dn >= 0 && x + side >= 0 && x + side < GW && sinks(i, dn + side)) { swap_cells(i, dn + side); return; }
    int at = i;
    for (int d = 1; d <= far; d++)
    {
        int nx = x + side * d;
        if (nx < 0 || nx >= GW || cell[i + side * d] != E_AIR) break;
        at = i + side * d;
    }
    if (at != i) swap_cells(i, at);
}

static int sand_step(void)                    // returns how many bangs there were
{
    int bangs = 0;
    memset(moved, 0, GW * GH);
    bool flip = fast_rnd() & 1;
    for (int y = GH - 1; y >= 0; y--)
        for (int k = 0; k < GW; k++)
        {
            int x = flip ? GW - 1 - k : k, i = y * GW + x, e = cell[i];
            if (!e || e == E_STONE || moved[i]) continue;
            uint32_t r = fast_rnd();
            int side = r & 1 ? 1 : -1;
            int nb[4] = {y < GH - 1 ? i + GW : -1, y > 0 ? i - GW : -1, x > 0 ? i - 1 : -1, x < GW - 1 ? i + 1 : -1};
            int dn = nb[0], up = nb[1];
            switch (e)
            {
            case E_FIRE: bangs += fire_turn(i, nb, r); break;
            case E_LAVA: if (!lava_turn(i, nb, r) && r % 3 == 0) flow(i, x, dn, side, 1); break;   // (thick: slow)
            case E_WATER:
            case E_OIL: flow(i, x, dn, side, 4); break;
            case E_SAND:
            case E_POWDER:
                if (dn < 0) break;
                if (sinks(i, dn)) swap_cells(i, dn);
                else if (x + side >= 0 && x + side < GW && sinks(i, dn + side)) swap_cells(i, dn + side);
                break;
            case E_STEAM:
                if (life[i] < 2) { put(i, (r >> 5) % 3 ? E_AIR : E_WATER); break; }
                life[i]--;
                if (up >= 0)
                {
                    int to = up + (x > 0 && x < GW - 1 ? (int)((r >> 6) % 3) - 1 : 0);
                    if (cell[to] == E_AIR) swap_cells(i, to);
                }
                break;
            case E_PLANT:                              // drinks water and grows
                for (int q = 0; q < 4; q++)
                    if (nb[q] >= 0 && cell[nb[q]] == E_WATER && r % 12 == 0)
                    {
                        put(nb[q], (r >> 8) % 3 ? E_PLANT : E_AIR);
                        if (up >= 0 && cell[up] == E_AIR) put(up, E_PLANT);
                        break;
                    }
                break;
            case E_ICE:                                // freezes the water around it, very slowly
                for (int q = 0; q < 4; q++)
                    if (nb[q] >= 0 && cell[nb[q]] == E_WATER && r % 130 == 0) put(nb[q], E_ICE);
                break;
            }
        }
    return bangs;
}

static void sand_spot(int cx, int cy, int r, int e)
{
    for (int y = cy - r; y <= cy + r; y++)
        for (int x = cx - r; x <= cx + r; x++)
        {
            if (x < 0 || y < 0 || x >= GW || y >= GH || (x - cx) * (x - cx) + (y - cy) * (y - cy) > r * r + 1) continue;
            int i = y * GW + x;
            if (e == E_AIR) put(i, E_AIR);
            else if (e == E_STONE || e == E_WOOD || e == E_ICE) put(i, e);
            else if (cell[i] == E_AIR && (fast_rnd() & 3) == 0) put(i, e);     // loose stuff: sprinkle
        }
}

static void sand_scene(int k)                 // something to start with
{
    memset(cell, 0, GW * GH);
    for (int x = 0; x < GW; x++)
        for (int y = GH - 3; y < GH; y++) put(y * GW + x, E_STONE);
    if (k == 0)        // a slide full of sand, a wooden hut, plants and a pond
    {
        for (int d = 0; d < 34; d++) sand_spot(18 + d, 22 + d / 2, 1, E_STONE);
        for (int x = 19; x < 46; x++)
            for (int y = 2; y < 19 + (x - 18) / 2; y++) put(y * GW + x, E_SAND);
        for (int y = 70; y < GH - 3; y++)
            for (int w = 0; w < 2; w++) { put(y * GW + 84 + w, E_WOOD); put(y * GW + 110 + w, E_WOOD); }
        for (int d = 0; d < 18; d++)
            for (int w = 0; w < 3; w++) { put((70 - d + w) * GW + 80 + d, E_WOOD); put((70 - d + w) * GW + 115 - d, E_WOOD); }
        for (int y = 84; y < GH - 3; y++)
            for (int x = 124; x < 156; x++) put(y * GW + x, E_WATER);
        for (int y = 82; y < GH - 3; y++) { put(y * GW + 123, E_STONE); put(y * GW + 156, E_STONE); }
        for (int x = 60; x < 78; x += 5) put((GH - 4) * GW + x, E_PLANT);
    }
    else               // a volcano between the sea and a heap of powder
    {
        for (int y = 36; y < GH - 3; y++)
        {
            int w = (y - 30) * 2 / 3;
            for (int x = 80 - w; x <= 80 + w; x++)
                put(y * GW + x, abs(x - 80) < 5 + (y > 80 ? y - 80 : 0) ? E_LAVA : E_STONE);
        }
        for (int y = 88; y < GH - 3; y++)
            for (int x = 0; x < GW; x++)
                if (cell[y * GW + x] == E_AIR) put(y * GW + x, x < 80 ? E_WATER : E_POWDER);
    }
}

void game_sand(void)
{
    if (!cell) cell = heap_caps_malloc(GW * GH, MALLOC_CAP_8BIT);
    if (!life) life = heap_caps_malloc(GW * GH, MALLOC_CAP_8BIT);
    if (!moved) moved = heap_caps_malloc(GW * GH, MALLOC_CAP_8BIT);
    if (!cell || !life || !moved)
    {
        ui_message("Not enough memory", "Restart the device and try again", C_RED);
        vTaskDelay(pdMS_TO_TICKS(2000));
        return;
    }
    seed = (uint32_t)rnd(1000000) + 7;
    int scene = 0, tool = 0;
    const int size = 4;
    sand_scene(scene);
    float cx = 80, cy = 14;
    fx_start();
    int64_t next_bang = 0;
    static uint16_t shade[E_N][8];            // 8 shades of every color, so a heap looks like grains
    for (int e = 0; e < E_N; e++)
        for (int s = 0; s < 8; s++)
        {
            int k = e == E_AIR ? 256 : e == E_STONE || e == E_WATER || e == E_ICE || e == E_STEAM ? 236 + s * 5 : 196 + s * 14;
            int r = (int)(E_RGB[e] >> 16) * k >> 8, g = (int)(E_RGB[e] >> 8 & 255) * k >> 8, b = (int)(E_RGB[e] & 255) * k >> 8;
            shade[e][s] = HEX((r > 255 ? 255 : r) << 16 | (g > 255 ? 255 : g) << 8 | (b > 255 ? 255 : b));
        }
    while (1)
    {
        int64_t t0 = millis();
        input_event_t ev = game_input();
        if (ev == EV_STOP) { tool = (tool + TOOLS - 1) % TOOLS; fx_play(FX_CLICK); }       // C: the one before
        else if (ev == EV_OPTION) { tool = (tool + 1) % TOOLS; fx_play(FX_CLICK); }        // MODE: the next one
        else if (ev == EV_SELECT_LONG && !input_click_held())                              // MENU (holding the click = pouring)
        {
            static const char *ans[3] = {"Next scene", "Empty", "Quit"};
            int a = ui_ask("Sand Lab", "What do you want to do?", ans, 3);
            if (a == 0) { scene = !scene; sand_scene(scene); }
            else if (a == 1) memset(cell, 0, GW * GH);
            else if (a == 2) { fx_stop(); return; }
        }
        cx += input_joy_x() * 0.022f;
        cy += input_stick_y() * 0.022f;
        cx = cx < 0 ? 0 : cx > GW - 1 ? GW - 1 : cx;
        cy = cy < 0 ? 0 : cy > GH - 1 ? GH - 1 : cy;
        bool pour = input_click_held() || input_btn(BTN_B);
        int tx, ty;
        if (touch_enabled() && touch_read(&tx, &ty))
        {
            if (ty >= BAR_Y)
            {
                int k = (tx - 4) * TOOLS / (SCREEN_W - 8);
                if (k >= 0 && k < TOOLS && k != tool) { tool = k; fx_play(FX_CLICK); }
            }
            else { cx = tx / 2; cy = ty / 2; pour = true; }
        }
        if (pour) sand_spot((int)cx, (int)cy, size, TOOL[tool]);
        if (sand_step() && millis() > next_bang) { fx_play(FX_BOOM); next_bang = millis() + 140; }

        // paint: two lines of the screen for every row of squares
        uint16_t *fb = lcd_framebuffer();
        static EXT_RAM_BSS_ATTR uint16_t line[GW * 2];
        for (int y = 0; y < GH; y++)
        {
            const uint8_t *c = cell + y * GW, *l = life + y * GW;
            for (int x = 0; x < GW; x++)
            {
                int e = c[x], s = e == E_FIRE || e == E_LAVA ? (int)(fast_rnd() & 7) : l[x] & 7;
                line[x * 2] = line[x * 2 + 1] = shade[e][s];
            }
            memcpy(fb + y * 2 * SCREEN_W, line, sizeof(line));
            memcpy(fb + (y * 2 + 1) * SCREEN_W, line, sizeof(line));
        }
        gfx_ring((int)cx * 2, (int)cy * 2, size * 2 + 2, 2, pour ? HEX(E_RGB[TOOL[tool]] | 0x404040) : C_WHITE);
        gfx_rect(0, BAR_Y, SCREEN_W, SCREEN_H - BAR_Y, C_BG);
        int w = (SCREEN_W - 8) / TOOLS;
        for (int k = 0; k < TOOLS; k++)
        {
            int x = 6 + k * w, y = BAR_Y + 18;
            if (k == tool) gfx_round_rect(x - 2, y - 2, w, 18, 6, C_WHITE);
            gfx_round_rect(x, y, w - 4, 14, 4, TOOL[k] == E_AIR ? C_CARD2 : HEX(E_RGB[TOOL[k]]));
            if (TOOL[k] == E_AIR) { gfx_line(x + 8, y + 3, x + 15, y + 10, 2, C_WHITE); gfx_line(x + 15, y + 3, x + 8, y + 10, 2, C_WHITE); }
        }
        const char *hint = "B / D: choose   #: more";
        gfx_text(8, BAR_Y, E_NAME[TOOL[tool]], F_BOLD_S, C_WHITE, 0);
        gfx_text(SCREEN_W - 8 - gfx_text_width(hint, F_SMALL), BAR_Y, hint, F_SMALL, C_DIM, 0);
        game_frame();
        int ms = (int)(millis() - t0);
        vTaskDelay(pdMS_TO_TICKS(ms < 24 ? 30 - ms : 6));
    }
}
