// Fun to watch and play with: Life (cells that live and die), Fractals (zoom into math), Chill (calm scenes).
#include "games.h"
#include "theme.h"
#include "touch.h"
#include "ui.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"

static input_event_t fun_input(void)
{
    input_event_t ev = input_poll();
    if (ev == EV_EXIT) exit_to_bootmenu();
    return ev;
}

// ================================================================== Life
// The rules (John Conway's Game of Life): a cell with 2 or 3 neighbors stays alive, an empty square with exactly
// 3 neighbors gets a new cell, all other cells die (too lonely or too crowded).

#define LW 64
#define LH 42
#define LC 5
#define LY 30
static EXT_RAM_BSS_ATTR uint8_t cells[LH][LW], next_cells[LH][LW];   // 0 = empty, else age (1 = just born)

static void life_step(void)
{
    for (int y = 0; y < LH; y++)
        for (int x = 0; x < LW; x++)
        {
            int n = 0;
            for (int dy = -1; dy <= 1; dy++)
                for (int dx = -1; dx <= 1; dx++)
                    if ((dx || dy) && cells[(y + dy + LH) % LH][(x + dx + LW) % LW]) n++;
            uint8_t c = cells[y][x];
            next_cells[y][x] = c ? ((n == 2 || n == 3) ? (c < 250 ? c + 1 : c) : 0) : (n == 3 ? 1 : 0);
        }
    memcpy(cells, next_cells, sizeof(cells));
}

static void life_put(const char *const *rows, int n, int x0, int y0)
{
    for (int r = 0; r < n; r++)
        for (int c = 0; rows[r][c]; c++)
            if (rows[r][c] == 'O') cells[(y0 + r) % LH][(x0 + c) % LW] = 1;
}

static void life_pattern(int k)
{
    static const char *glider[] = {".O.", "..O", "OOO"};
    static const char *ship[] = {".O..O", "O....", "O...O", "OOOO."};
    static const char *pulsar[] = {"..OOO...OOO..", ".............", "O....O.O....O", "O....O.O....O", "O....O.O....O",
                                   "..OOO...OOO..", ".............", "..OOO...OOO..", "O....O.O....O", "O....O.O....O",
                                   "O....O.O....O", ".............", "..OOO...OOO.."};
    static const char *gun[] = {"........................O...........", "......................O.O...........",
                                "............OO......OO............OO", "...........O...O....OO............OO",
                                "OO........O.....O...OO..............", "OO........O...O.OO....O.O...........",
                                "..........O.....O.......O...........", "...........O...O....................",
                                "............OO......................"};
    switch (k)
    {
    case 0: for (int i = 0; i < 5; i++) life_put(glider, 3, 4 + i * 12, 4 + i * 7); break;
    case 1: life_put(ship, 4, 4, 10); life_put(ship, 4, 4, 26); break;
    case 2: life_put(pulsar, 13, 25, 14); break;
    case 3: life_put(gun, 9, 2, 4); break;
    }
}

static uint16_t age_color(int a)
{
    static const unsigned C[6] = {0xFFFFFF, 0x9AF0C0, 0x55DB9A, 0x2EB0A0, 0x2A80C0, 0x4A50B0};
    return HEX(C[a < 2 ? 0 : a < 4 ? 1 : a < 8 ? 2 : a < 16 ? 3 : a < 40 ? 4 : 5]);
}

void game_life(void)
{
    static const char *const BTN[] = {"Play", "Step", "Mix", "Clear", "Shapes"};
    bool run = false;
    int cx = LW / 2, cy = LH / 2, speed = 2, gen = 0, shape = 0;
    memset(cells, 0, sizeof(cells));
    life_pattern(0);
    int64_t next = 0;
    int tx, ty;
    while (touch_tap(&tx, &ty)) {}
    while (1)
    {
        int64_t now = millis();
        if (run && now >= next) { life_step(); gen++; next = now + (speed == 0 ? 400 : speed == 1 ? 180 : speed == 2 ? 80 : 20); }
        gfx_clear(HEX(0x05100C));
        // buttons at the top
        for (int i = 0; i < 5; i++)
        {
            bool on = i == 0 && run;
            gfx_round_rect(2 + i * 52, 3, 49, 22, 7, on ? HEX(0xFF6A5A) : HEX(0x1F8A70));
            gfx_text_center(26 + i * 52, 7, on ? "Stop" : BTN[i], F_BOLD_S, HEX(0xFFFFFF));
        }
        char s[24];
        int alive = 0;
        for (int y = 0; y < LH; y++) for (int x = 0; x < LW; x++) alive += cells[y][x] != 0;
        snprintf(s, sizeof(s), "%d", gen);
        gfx_text(266, 2, "gen", F_SMALL, HEX(0x6A9A8A), 0);
        gfx_text(266, 14, s, F_BOLD_S, HEX(0xC0F0E0), 0);
        snprintf(s, sizeof(s), "%d", alive);
        gfx_text(296, 14, s, F_SMALL, HEX(0x6A9A8A), 0);
        for (int y = 0; y < LH; y++)
            for (int x = 0; x < LW; x++)
                if (cells[y][x]) gfx_rect(x * LC, LY + y * LC, LC - 1, LC - 1, age_color(cells[y][x]));
        if (!run) gfx_frame(cx * LC - 1, LY + cy * LC - 1, LC + 1, LC + 1, 1, C_YELLOW);
        lcd_flush();

        input_event_t ev = fun_input();
        int act = -1;
        if (!run)
        {
            if (ev == EV_LEFT) cx = (cx + LW - 1) % LW;
            if (ev == EV_RIGHT) cx = (cx + 1) % LW;
            if (ev == EV_UP) cy = (cy + LH - 1) % LH;
            if (ev == EV_DOWN) cy = (cy + 1) % LH;
            if (ev == EV_SELECT) cells[cy][cx] = cells[cy][cx] ? 0 : 1;
        }
        else
        {
            if (ev == EV_UP && speed < 3) speed++;
            if (ev == EV_DOWN && speed > 0) speed--;
            if (ev == EV_SELECT) act = 0;
        }
        if (ev == EV_SELECT_LONG) act = 0;
        if (ev == EV_OPTION) act = 2;
        if (ev == EV_STOP) return;
        // touch: draw cells with a finger, or the buttons
        int x, y;
        static int last_x = -1, last_y = -1;
        if (touch_read(&x, &y) && y >= LY)
        {
            int gx = x / LC, gy = (y - LY) / LC;
            if (gx >= 0 && gx < LW && gy >= 0 && gy < LH && (gx != last_x || gy != last_y)) { cells[gy][gx] = 1; last_x = gx; last_y = gy; }
        }
        else last_x = last_y = -1;
        if (touch_tap(&tx, &ty) && ty < LY - 3 && tx < 260) act = tx / 52;
        switch (act)
        {
        case 0: run = !run; next = 0; break;
        case 1: run = false; life_step(); gen++; break;
        case 2: for (int i = 0; i < LW * LH / 5; i++) cells[rnd(LH)][rnd(LW)] = 1; break;
        case 3: memset(cells, 0, sizeof(cells)); gen = 0; break;
        case 4: memset(cells, 0, sizeof(cells)); gen = 0; shape = (shape + 1) % 4; life_pattern(shape); break;
        }
        vTaskDelay(pdMS_TO_TICKS(run ? 5 : 15));
    }
}

// ================================================================== Fractals
// The Mandelbrot set: for every point c on the screen, z = z*z + c again and again. The color = how fast z flies away.

static uint16_t frac_pal[64];

static void make_palette(int style)
{
    for (int i = 0; i < 64; i++)
    {
        float f = i / 64.0f;
        int r, g, b;
        if (style == 0) { r = 128 + 127 * sinf(6.28f * f + 0); g = 128 + 127 * sinf(6.28f * f + 2.1f); b = 128 + 127 * sinf(6.28f * f + 4.2f); }
        else if (style == 1) { r = (int)(255 * fminf(1, f * 3)); g = (int)(255 * fmaxf(0, fminf(1, f * 3 - 1))); b = (int)(255 * fmaxf(0, f * 3 - 2)); }
        else { r = (int)(40 + 60 * f); g = (int)(120 + 135 * f); b = 255; if (i & 1) { r /= 2; g /= 2; } }
        frac_pal[i] = RGB(r, g, b);
    }
}

void app_fractal(void)
{
    double cx = -0.6, cy = 0, scale = 3.2 / SCREEN_W;   // the middle of the screen and the size of one pixel
    bool julia = false;
    double jx = -0.8, jy = 0.156;
    int style = 0, iters = 64;
    make_palette(style);
    uint16_t *fb = lcd_framebuffer();
    int row = 0;
    bool dirty = true;
    int tx, ty;
    while (touch_tap(&tx, &ty)) {}
    int64_t hint_until = millis() + 3000;
    while (1)
    {
        if (dirty) { row = 0; dirty = false; iters = 64 + (int)(12 * log2(3.2 / SCREEN_W / scale + 1)); if (iters > 400) iters = 400; }
        // a few rows every time, so the buttons keep working
        for (int k = 0; k < 6 && row < SCREEN_H; k++, row++)
        {
            float y0 = (float)(cy + (row - SCREEN_H / 2) * scale);
            for (int x = 0; x < SCREEN_W; x++)
            {
                float x0 = (float)(cx + (x - SCREEN_W / 2) * scale);
                float zx = julia ? x0 : 0, zy = julia ? y0 : 0, ax = julia ? (float)jx : x0, ay = julia ? (float)jy : y0;
                int i = 0;
                while (i < iters)
                {
                    float xx = zx * zx, yy = zy * zy;
                    if (xx + yy > 4) break;
                    zy = 2 * zx * zy + ay;
                    zx = xx - yy + ax;
                    i++;
                }
                fb[row * SCREEN_W + x] = i >= iters ? HEX(0x000000) : frac_pal[(i * 2) & 63];
            }
        }
        static bool hint_drawn;
        if (hint_drawn && millis() >= hint_until) { hint_drawn = false; dirty = true; }   // draw it again without the help box
        if (millis() < hint_until && row >= SCREEN_H)
        {
            hint_drawn = true;
            gfx_round_rect(10, 200, 300, 34, 10, HEX(0x101018));
            gfx_text_center(SCREEN_W / 2, 203, "Tap / click: zoom in   C or B: out   stick: move", F_SMALL, HEX(0xFFFFFF));
            gfx_text_center(SCREEN_W / 2, 218, "D: colors   #: other fractal   all out + B: back", F_SMALL, HEX(0xB0B0C0));
        }
        lcd_flush();

        input_event_t ev = fun_input();
        if (ev == EV_LEFT) { cx -= scale * 40; dirty = true; }
        if (ev == EV_RIGHT) { cx += scale * 40; dirty = true; }
        if (ev == EV_UP) { cy -= scale * 40; dirty = true; }
        if (ev == EV_DOWN) { cy += scale * 40; dirty = true; }
        if (ev == EV_SELECT) { if (scale > 1e-7) scale /= 2; dirty = true; }
        if (ev == EV_STOP) { if (scale < 3.2 / SCREEN_W) { scale *= 2; dirty = true; } else return; }
        if (ev == EV_OPTION) { style = (style + 1) % 3; make_palette(style); dirty = true; }
        if (ev == EV_SELECT_LONG)
        {
            julia = !julia;
            if (julia) { jx = cx; jy = cy; cx = 0; cy = 0; }
            else { cx = -0.6; cy = 0; }
            scale = 3.2 / SCREEN_W;
            dirty = true;
        }
        if (touch_tap(&tx, &ty))
        {
            cx += (tx - SCREEN_W / 2) * scale;
            cy += (ty - SCREEN_H / 2) * scale;
            if (scale > 1e-7) scale /= 2;
            dirty = true;
        }
        vTaskDelay(pdMS_TO_TICKS(row >= SCREEN_H ? 20 : 1));
    }
}

// ================================================================== Chill: calm scenes

typedef struct { float x, y, vx, vy, life; uint16_t c; } dot_t;
#define DOTS 160

static void scene_aquarium(int64_t t, dot_t *d, bool poke)
{
    // water
    for (int y = 0; y < SCREEN_H; y += 4) gfx_rect(0, y, SCREEN_W, 4, RGB(10, 40 + y / 4, 90 + y / 3));
    // light rays
    for (int k = 0; k < 4; k++)
    {
        int x = (int)(60 + k * 80 + 20 * sinf(t / 2000.0f + k));
        gfx_triangle(x, 0, x + 24, 0, x + 50, SCREEN_H, RGB(30, 80, 130));
    }
    // sand + seaweed
    gfx_rect(0, 214, SCREEN_W, 26, HEX(0xC8A86A));
    for (int k = 0; k < 7; k++)
    {
        int bx = 20 + k * 46;
        for (int s = 0; s < 12; s++)
        {
            int x = bx + (int)(6 * sinf(t / 600.0f + s * 0.5f + k));
            gfx_circle(x, 214 - s * 6, 4, k % 2 ? HEX(0x2E8A3A) : HEX(0x3AA04A));
        }
    }
    // fish (d[0..7]) swim, bubbles (the rest) rise
    for (int i = 0; i < 8; i++)
    {
        dot_t *f = &d[i];
        if (f->life <= 0) { f->life = 1; f->y = 30 + rnd(160); f->vx = (rnd(2) ? 1 : -1) * (0.6f + rnd(10) / 10.0f); f->x = f->vx > 0 ? -30 : SCREEN_W + 30; static const unsigned FC[5] = {0xFF9A3A, 0xFFD040, 0x5AC8FF, 0xFF6AB0, 0xA0FF70}; unsigned fc = FC[rnd(5)]; f->c = HEX(fc); }
        if (poke) f->vx *= 2.5f;
        f->x += f->vx;
        f->y += sinf(t / 500.0f + i) * 0.4f;
        if (fabsf(f->vx) > 1.6f) f->vx *= 0.97f;
        if (f->x < -40 || f->x > SCREEN_W + 40) f->life = 0;
        int x = (int)f->x, y = (int)f->y, dir = f->vx > 0 ? 1 : -1;
        gfx_circle(x, y, 8, f->c);
        gfx_triangle(x - dir * 6, y, x - dir * 16, y - 7, x - dir * 16, y + 7, f->c);
        gfx_circle(x + dir * 4, y - 2, 2, HEX(0xFFFFFF));
        gfx_circle(x + dir * 4, y - 2, 1, HEX(0x101010));
    }
    for (int i = 8; i < 40; i++)
    {
        dot_t *b = &d[i];
        if (b->life <= 0 || b->y < -5) { b->life = 1; b->x = rnd(SCREEN_W); b->y = SCREEN_H + rnd(200); b->vy = -(0.5f + rnd(10) / 10.0f); }
        b->y += b->vy;
        b->x += sinf((b->y + i * 10) / 20.0f) * 0.3f;
        gfx_circle((int)b->x, (int)b->y, 2 + i % 3, HEX(0x9AE0FF));
    }
}

static void scene_fireworks(int64_t t, dot_t *d, bool poke)
{
    gfx_clear(HEX(0x05060E));
    for (int k = 0; k < 40; k++) gfx_rect((k * 97) % SCREEN_W, (k * 53) % 150, 1, 1, HEX(0x8080A0));   // stars
    gfx_rect(0, 220, SCREEN_W, 20, HEX(0x0A0C14));
    static int64_t next_boom;
    if (poke || t > next_boom)
    {
        next_boom = t + 500 + rnd(900);
        int x = 40 + rnd(240), y = 40 + rnd(100);
        static const unsigned C[6] = {0xFF4A6A, 0xFFD040, 0x5AC8FF, 0x7AFF6A, 0xC080FF, 0xFFFFFF};
        uint16_t c = HEX(C[rnd(6)]);
        int made = 0;
        for (int i = 0; i < DOTS && made < 50; i++)
            if (d[i].life <= 0)
            {
                float a = made * 0.1257f, sp = 1.2f + (made % 5) * 0.5f;
                d[i] = (dot_t){x, y, cosf(a) * sp, sinf(a) * sp, 1.0f, c};
                made++;
            }
        sfx_tone(80 + rnd(60), 60);
    }
    for (int i = 0; i < DOTS; i++)
    {
        dot_t *p = &d[i];
        if (p->life <= 0) continue;
        p->x += p->vx;
        p->y += p->vy;
        p->vy += 0.035f;
        p->vx *= 0.985f;
        p->life -= 0.012f;
        if (p->life > 0.15f || (t / 60 + i) % 2) gfx_rect((int)p->x, (int)p->y, 2, 2, p->c);
    }
}

static void scene_lava(int64_t t, uint16_t *fb)
{
    // 6 warm blobs: every pixel adds up how close it is to each blob
    float bx[6], by[6];
    for (int k = 0; k < 6; k++)
    {
        bx[k] = 40 + 20 * k + 25 * sinf(t / (3000.0f + k * 700) + k);
        by[k] = 60 + 50 * sinf(t / (4000.0f + k * 900) + k * 2);
    }
    for (int y = 0; y < 60; y++)
        for (int x = 0; x < 80; x++)
        {
            float s = 0;
            for (int k = 0; k < 6; k++)
            {
                float dx = (x * 2 - bx[k]) , dy = (y * 2 - by[k]);
                s += 900.0f / (dx * dx + dy * dy + 1);
            }
            uint16_t c;
            if (s > 2.2f) c = RGB(255, (int)fminf(220, 80 + s * 20), 40);
            else if (s > 1.6f) c = RGB(255, 90, 30);
            else c = RGB(40 + y, 10, 60 + y);
            for (int q = 0; q < 4; q++)
            {
                uint16_t *row = fb + (y * 4 + q) * SCREEN_W + x * 4;
                row[0] = row[1] = row[2] = row[3] = c;
            }
        }
}

static void scene_rain(int64_t t, dot_t *d, bool poke)
{
    for (int y = 0; y < SCREEN_H; y += 4) gfx_rect(0, y, SCREEN_W, 4, RGB(30 + y / 12, 40 + y / 10, 60 + y / 8));
    // a far city with some lit windows
    for (int k = 0; k < 10; k++)
    {
        int h = 40 + (k * 37) % 70, x = k * 32;
        gfx_rect(x, SCREEN_H - h, 30, h, HEX(0x161C28));
        for (int w = 0; w < h / 12; w++) if ((k * 7 + w * 3) % 4 == 0) gfx_rect(x + 6 + (w % 3) * 8, SCREEN_H - h + 6 + w * 10, 4, 5, HEX(0xFFD070));
    }
    static int64_t flash;
    if (poke) { flash = t + 120; sfx_tone(60, 300); }
    if (t < flash) gfx_clear(HEX(0xE0E8FF));
    for (int i = 0; i < 120; i++)
    {
        dot_t *r = &d[i];
        if (r->life <= 0 || r->y > SCREEN_H) { r->life = 1; r->x = rnd(SCREEN_W + 60); r->y = -rnd(SCREEN_H); r->vy = 5 + rnd(4); }
        r->y += r->vy;
        r->x -= r->vy * 0.25f;
        gfx_rect((int)r->x, (int)r->y, 1, 7, HEX(0x8AA0C8));
    }
}

static void scene_stars(int64_t t, dot_t *d, bool poke)
{
    gfx_clear(HEX(0x000006));
    static float speed = 1;
    if (poke) speed = 8;
    speed += (1 - speed) * 0.02f;
    for (int i = 0; i < DOTS; i++)
    {
        dot_t *s = &d[i];   // x, y = place in space, life = how far away
        if (s->life <= 0.05f) { s->x = (rnd(2000) - 1000) / 10.0f; s->y = (rnd(2000) - 1000) / 10.0f; s->life = 1 + rnd(100) / 50.0f; }
        float z0 = s->life;
        s->life -= 0.006f * speed;
        float z = s->life;
        int x = SCREEN_W / 2 + (int)(s->x / z), y = SCREEN_H / 2 + (int)(s->y / z);
        int x0 = SCREEN_W / 2 + (int)(s->x / z0), y0 = SCREEN_H / 2 + (int)(s->y / z0);
        if (x < 0 || x >= SCREEN_W || y < 0 || y >= SCREEN_H) { s->life = 0; continue; }
        int b = (int)(255 * (1 - z / 3)); if (b < 40) b = 40;
        uint16_t c = RGB(b, b, 255);
        int steps = abs(x - x0) > abs(y - y0) ? abs(x - x0) : abs(y - y0);
        if (steps > 12) steps = 12;
        for (int k = 0; k <= steps; k++) gfx_rect(x0 + (x - x0) * k / (steps ? steps : 1), y0 + (y - y0) * k / (steps ? steps : 1), z < 0.6f ? 2 : 1, z < 0.6f ? 2 : 1, c);
    }
}

void app_chill(void)
{
    static const char *const NAMES[] = {"Aquarium", "Fireworks", "Lava lamp", "Rain", "Stars"};
    const int N = 5;
    dot_t *d = heap_caps_calloc(DOTS, sizeof(dot_t), MALLOC_CAP_SPIRAM);
    if (!d) return;
    int scene = score_load("chill", 0);
    if (scene < 0 || scene >= N) scene = 0;
    int64_t t0 = millis(), name_until = millis() + 2000;
    int tx, ty;
    while (touch_tap(&tx, &ty)) {}
    while (1)
    {
        int64_t t = millis() - t0;
        input_event_t ev = fun_input();
        bool poke = false;
        if (ev == EV_RIGHT || ev == EV_LEFT)
        {
            scene = (scene + (ev == EV_RIGHT ? 1 : N - 1)) % N;
            memset(d, 0, DOTS * sizeof(dot_t));
            name_until = millis() + 1500;
            score_save("chill", scene);
        }
        if (ev == EV_SELECT) poke = true;
        if (ev == EV_STOP) break;
        if (touch_tap(&tx, &ty)) poke = true;
        switch (scene)
        {
        case 0: scene_aquarium(t, d, poke); break;
        case 1: scene_fireworks(t, d, poke); break;
        case 2: scene_lava(t, lcd_framebuffer()); break;
        case 3: scene_rain(t, d, poke); break;
        case 4: scene_stars(t, d, poke); break;
        }
        if (millis() < name_until)
        {
            gfx_round_rect(SCREEN_W / 2 - 80, 8, 160, 40, 12, HEX(0x101018));
            gfx_text_center(SCREEN_W / 2, 11, NAMES[scene], F_BOLD, HEX(0xFFFFFF));
            gfx_text_center(SCREEN_W / 2, 29, "< > other   tap / click: magic", F_SMALL, HEX(0xA0A0B0));
        }
        lcd_flush();
        vTaskDelay(pdMS_TO_TICKS(16));
    }
    free(d);
}
