// Fizz Tap: pour drinks for a line of funny customers. Stop exactly on the line for a PERFECT!
// The joystick is a crank: turn it in circles to pour (faster circles = faster pour). The foam rises,
// then sinks a bit: wait, top it up, and serve. Every day gets busier; spend your tips in the shop.
//   stick in circles = pour      hold B = pour slowly      click / A / C (or tap the bell) = serve
//   hold MODE or tilt the device = tilt the glass (less foam)      MENU = pause
// Customers are random: robots, aliens, ghosts, cats, frogs, dinos, slimes, wizards, penguins...
#include "games.h"
#include "fx.h"
#include "mpu.h"
#include "touch.h"
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

// ---------------------------------------------------------------- drinks + customers

typedef struct { const char *name; unsigned col, dark, foam_col; float foam, speed; } drink_t;
static const drink_t DRINKS[] = {
    {"Cola",        0x6A2C10, 0x3A1606, 0xE8D2B0, 0.30f, 1.00f},
    {"Orange Fizz", 0xFF8A1E, 0xC85A08, 0xFFF0D8, 0.28f, 1.00f},
    {"Grape Pop",   0x8E3CC8, 0x58207E, 0xEEDCFF, 0.30f, 1.00f},
    {"Lemon Spark", 0xC8E83C, 0x8AAA18, 0xFFFFF0, 0.55f, 1.10f},
    {"Cream Soda",  0xE0A040, 0xA86A18, 0xFFF6E0, 0.42f, 1.00f},
    {"Berry Shake", 0xFF6FA8, 0xD03C78, 0xFFE0EE, 0.05f, 0.55f},
    {"Blue Fizz",   0x2EA8FF, 0x1660B8, 0xE0F4FF, 0.36f, 1.05f},
};
#define DRINK_N (int)(sizeof(DRINKS) / sizeof(DRINKS[0]))

enum { K_ROBOT, K_ALIEN, K_GHOST, K_CAT, K_FROG, K_DINO, K_SLIME, K_WIZARD, K_PENGUIN, K_OCTO, K_MONSTER, K_BUNNY, K_N };
static const char *const KIND_HELLO[K_N] = {"BEEP BOOP:", "Earth drink!", "Boooo...", "Meow!", "Ribbit!", "RAWR!",
                                           "Blub blub...", "By magic:", "Brr!", "8 arms, 1", "GRR!", "Hop hop!"};
static const char *const KIND_PERFECT[K_N] = {"PERFECT.EXE!", "Out of this world!", "Boo-tiful!", "Purr-fect!",
                                             "Toad-ally perfect!", "DINO-MITE!", "Slime-tastic!", "Pure magic!",
                                             "Ice cold, perfect!", "8 out of 8!", "GRR... GOOD!", "Hop-py now!"};
static const char *const FIRST[] = {"Captain", "Sir", "Lady", "Dr.", "Little", "Big", "Professor", "Mister", "Miss", "Baron", "Grandma", "Agent"};
static const char *const LAST[] = {"Bloop", "Zork", "Pickles", "Noodle", "Fizzle", "Wobble", "Gizmo", "Sprocket", "Mochi",
                                   "Taco", "Blip", "Waffles", "Snorkel", "Pudding", "Sparkle", "Beans"};
static const unsigned TINT[] = {0x5AA9FF, 0x55DB9A, 0xFF7EB6, 0xFFB454, 0xB98CFF, 0xFF6868, 0x39D6C2, 0xFFE066, 0x8BC34A, 0xA0A8B8};

typedef struct {
    int kind, drink, target;
    unsigned tint, hat;
    char name[32], say[64];
    float x, patience, patience_max;
} cust_t;

// ---------------------------------------------------------------- game state

enum { S_WALKIN, S_POUR, S_SLIDE, S_REACT, S_WALKOUT };
enum { R_PERFECT, R_GREAT, R_CLOSE, R_LITTLE, R_MUCH, R_SPILL, R_SLOW };
static const char *const RATE_TXT[] = {"PERFECT!", "GREAT!", "CLOSE ENOUGH!", "TOO LITTLE!", "TOO MUCH!", "OVERFLOW!", "TOO SLOW!"};

static cust_t cu;
static int state, day, hearts, max_hearts, score, coins, combo, perfects, served, day_goal, day_left;
static int up_speed, up_foam, up_wait, up_heart;   // shop levels
static float liq, foam, tilt, glass_x, crank_ang, crank_speed, pour_rate, state_t;
static bool spilled;
static int rating, last_points;
static int64_t flash_until, freeze_until;

typedef struct { float x, y, vx, vy, life; uint16_t c; uint8_t kind; } part_t;   // kind 0 dot, 1 star, 2 drip, 3 heart, 4 steam, 5 bubble
#define PARTS 90
static EXT_RAM_BSS_ATTR part_t parts[PARTS];

static uint16_t c16(unsigned c) { return RGB((c >> 16) & 255, (c >> 8) & 255, c & 255); }
static unsigned mixc(unsigned a, unsigned b, int k)
{
    int r = ((a >> 16) & 255) + ((((int)(b >> 16) & 255) - (int)((a >> 16) & 255)) * k >> 8);
    int g = ((a >> 8) & 255) + ((((int)(b >> 8) & 255) - (int)((a >> 8) & 255)) * k >> 8);
    int bb = (a & 255) + ((((int)b & 255) - (int)(a & 255)) * k >> 8);
    return (unsigned)r << 16 | (unsigned)g << 8 | (unsigned)bb;
}
static float frand(float a, float b) { return a + (b - a) * rnd(1000) / 1000.0f; }

static void spawn(float x, float y, float vx, float vy, float life, uint16_t c, int kind)
{
    for (int i = 0; i < PARTS; i++)
        if (parts[i].life <= 0) { parts[i] = (part_t){x, y, vx, vy, life, c, (uint8_t)kind}; return; }
}

// ---------------------------------------------------------------- layout

#define COUNTER_Y 168
#define GLASS_X0 64
#define GLASS_W 50
#define GLASS_H 88             // inside, in pixels (= 100 %)
#define GLASS_BOT (COUNTER_Y - 4)
#define NOZZLE_X 89
#define NOZZLE_Y 66
#define CUST_X 252
#define BELL_X 150
#define BELL_Y 160

// ---------------------------------------------------------------- a new customer

static void new_customer(void)
{
    cu.kind = rnd(K_N);
    int unlocked = 2 + day - 1;
    if (unlocked > DRINK_N) unlocked = DRINK_N;
    cu.drink = rnd(unlocked);
    cu.target = 52 + rnd(38);
    cu.tint = TINT[rnd(sizeof(TINT) / sizeof(TINT[0]))];
    cu.hat = TINT[rnd(sizeof(TINT) / sizeof(TINT[0]))];
    snprintf(cu.name, sizeof(cu.name), "%s %s", FIRST[rnd(sizeof(FIRST) / sizeof(FIRST[0]))], LAST[rnd(sizeof(LAST) / sizeof(LAST[0]))]);
    snprintf(cu.say, sizeof(cu.say), "%s %s%s", KIND_HELLO[cu.kind], DRINKS[cu.drink].name, cu.kind == K_ROBOT ? "." : "!");
    float p = 17.0f - (day < 9 ? day : 9) + up_wait * 3.0f;
    cu.patience = cu.patience_max = p;
    cu.x = 360;
    liq = foam = 0;
    spilled = false;
    glass_x = GLASS_X0;
    state = S_WALKIN;
    state_t = 0;
    fx_playv(FX_STEP, 0.6f, 1);
}

static void start_day(void)
{
    day_goal = 4 + day;
    day_left = day_goal;
    new_customer();
}

// ---------------------------------------------------------------- drawing: the bar

static void draw_room(int64_t now)
{
    // the wall: soft stripes
    for (int y = 16; y < COUNTER_Y; y += 4)
        gfx_rect(0, y, SCREEN_W, 4, c16(mixc(0x2A1F4A, 0x452A5A, (y - 16) * 256 / (COUNTER_Y - 16))));
    // shelves with bottles behind the customer
    for (int s = 0; s < 2; s++)
    {
        int y = 74 + s * 44;
        gfx_rect(160, y, 160, 4, HEX(0x8A5A30));
        gfx_rect(160, y + 4, 160, 2, HEX(0x5A3618));
        for (int b = 0; b < 9; b++)
        {
            int bx = 166 + b * 17 + (s ? 6 : 0), bh = 16 + (b * 7 + s * 5) % 10;
            unsigned c = DRINKS[(b + s * 3) % DRINK_N].col;
            gfx_round_rect(bx, y - bh, 10, bh, 3, c16(mixc(c, 0x2A1F4A, 90)));
            gfx_rect(bx + 3, y - bh - 5, 4, 6, c16(mixc(c, 0x2A1F4A, 120)));
            gfx_rect(bx + 2, y - bh + 3, 2, bh - 6, c16(mixc(c, 0xFFFFFF, 120)));
        }
    }
    // the counter
    gfx_rect(0, COUNTER_Y, SCREEN_W, 8, HEX(0xC88A4A));
    gfx_rect(0, COUNTER_Y, SCREEN_W, 2, HEX(0xF0B878));
    gfx_rect(0, COUNTER_Y + 8, SCREEN_W, SCREEN_H - COUNTER_Y - 8, HEX(0x7A4A24));
    for (int x = 0; x < SCREEN_W; x += 40) gfx_rect(x, COUNTER_Y + 8, 2, SCREEN_H - COUNTER_Y - 8, HEX(0x5A3418));
    gfx_rect(0, COUNTER_Y + 8, SCREEN_W, 2, HEX(0x4A2A10));
}

// the fizz machine with its crank wheel
static void draw_machine(void)
{
    const drink_t *d = &DRINKS[cu.drink];
    gfx_round_rect(44, 20, 96, 40, 10, HEX(0x9AA8B8));
    gfx_round_rect(46, 22, 92, 36, 9, HEX(0xC8D2DE));
    gfx_rect(50, 26, 84, 3, HEX(0xEEF4FA));
    gfx_round_rect(54, 32, 66, 20, 6, c16(d->col));
    gfx_text_center(87, 35, d->name, F_SMALL, HEX(0xFFFFFF));
    // the nozzle
    gfx_rect(NOZZLE_X - 6, 58, 12, 4, HEX(0x8A96A4));
    gfx_rect(NOZZLE_X - 3, 62, 6, NOZZLE_Y - 62, HEX(0x6A7684));
    // the crank wheel: it turns with the joystick
    int cx = 150, cy = 40;
    gfx_circle(cx, cy, 15, HEX(0x6A7684));
    gfx_circle(cx, cy, 12, HEX(0xB8C4D0));
    for (int k = 0; k < 3; k++)
    {
        float a = crank_ang + k * 2.0944f;
        gfx_triangle(cx - 2, cy, cx + 2, cy, cx + (int)(cosf(a) * 11), cy + (int)(sinf(a) * 11), HEX(0x6A7684));
    }
    int hx = cx + (int)(cosf(crank_ang) * 12), hy = cy + (int)(sinf(crank_ang) * 12);
    gfx_circle(hx, hy, 5, HEX(0xE03A3A));
    gfx_circle(hx - 1, hy - 1, 2, HEX(0xFF9A9A));
    gfx_circle(cx, cy, 3, HEX(0x4A5664));
}

// the glass (sheared when tilted), the drink, the foam and the line
static void draw_glass(float gx, int64_t now, bool show_line)
{
    const drink_t *d = &DRINKS[cu.drink];
    int lp = (int)(liq * GLASS_H / 100), tp = (int)((liq + foam) * GLASS_H / 100);
    if (tp > GLASS_H) tp = GLASS_H;
    int target_px = cu.target * GLASS_H / 100;
    for (int i = -4; i < GLASS_H + 2; i++)   // i = row from the bottom (negative: the thick glass bottom)
    {
        int y = GLASS_BOT - i;
        int sh = (int)((i > 0 ? i : 0) * tilt * 0.25f);
        int x = (int)gx + sh;
        if (i < 0) { gfx_rect(x - 3, y, GLASS_W + 6, 1, HEX(0xB8E0F0)); continue; }
        gfx_rect(x - 3, y, 2, 1, HEX(0xD8F0FF));            // the walls
        gfx_rect(x + GLASS_W + 1, y, 2, 1, HEX(0xA8D0E8));
        if (i < lp)
        {
            unsigned c = mixc(d->dark, d->col, i * 256 / GLASS_H + 40 > 256 ? 256 : i * 256 / GLASS_H + 40);
            gfx_rect(x, y, GLASS_W, 1, c16(c));
            gfx_rect(x + 4, y, 3, 1, c16(mixc(c, 0xFFFFFF, 90)));   // shine
        }
        else if (i < tp)
        {
            unsigned c = ((i + (now / 90)) % 5 == 0) ? mixc(d->foam_col, 0xFFFFFF, 160) : d->foam_col;
            gfx_rect(x, y, GLASS_W, 1, c16(c));
        }
        else gfx_rect(x, y, GLASS_W, 1, HEX(0x3A3260));
        if (i == tp && tp > lp)   // bumpy foam top
            for (int k = 0; k < GLASS_W; k += 6) gfx_circle(x + k + 3, y, 3, c16(d->foam_col));
        if (show_line && i == target_px)
        {
            bool close = fabsf(liq + foam - cu.target) < 3 && ((now / 120) % 2);
            uint16_t lc = close ? HEX(0xFFFFFF) : HEX(0xFFE066);
            for (int k = 0; k < GLASS_W; k += 6) gfx_rect(x + k, y, 4, 2, lc);
            gfx_triangle(x - 12, y - 5, x - 12, y + 5, x - 5, y, lc);
            gfx_triangle(x + GLASS_W + 12, y - 5, x + GLASS_W + 12, y + 5, x + GLASS_W + 5, y, lc);
        }
    }
    gfx_rect((int)gx - 3, GLASS_BOT - GLASS_H - 2, 2, 2, HEX(0xFFFFFF));
}

// ---------------------------------------------------------------- drawing: the customers

static void eyes(int x, int y, int gap, int mood, int64_t now, uint16_t white, int r)
{
    bool blink = (now / 100) % 31 == 0;
    for (int s = -1; s <= 1; s += 2)
    {
        int ex = x + s * gap;
        if (mood == 4)   // star eyes
        {
            gfx_triangle(ex - r, y - 1, ex + r, y - 1, ex, y + r, HEX(0xFFD000));
            gfx_triangle(ex - r, y + r / 2, ex + r, y + r / 2, ex, y - r, HEX(0xFFD000));
            continue;
        }
        if (blink) { gfx_rect(ex - r, y, r * 2, 2, HEX(0x1A1020)); continue; }
        gfx_circle(ex, y, r, white);
        int px = mood == 1 ? -s : 0, py = mood == 2 ? -1 : 1;
        gfx_circle(ex + px * (r / 3), y + py, r / 2 + 1, HEX(0x1A1020));
        gfx_circle(ex + px * (r / 3) - 1, y + py - 1, 1, HEX(0xFFFFFF));
        if (mood == 3) gfx_triangle(ex - r - 1, y - r - 3 + (s < 0 ? 0 : 4), ex + r + 1, y - r - 3 + (s < 0 ? 4 : 0), ex, y - r + 1, HEX(0x1A1020));   // angry brows
    }
}

// a smile that doesn't need a "cut": a thick arc made of dots
static void smile(int x, int y, int w, uint16_t c)
{
    for (int k = -w; k <= w; k++)
    {
        int dy = (w * w - k * k) * 3 / (w * w * 2 + 1);
        gfx_rect(x + k, y + dy, 2, 2, c);
    }
}

static void face(int x, int y, int mood, int64_t now, int size)
{
    eyes(x, y, size, mood, now, HEX(0xFFFFFF), size / 2 + 2);
    int my = y + size + 2;
    if (mood == 2 || mood == 4) smile(x, my, size - 2, HEX(0x1A1020));
    else if (mood == 3) { gfx_circle(x, my + 3, size / 2, HEX(0x1A1020)); gfx_circle(x, my + 5, size / 3, HEX(0xFF5A6A)); }
    else if (mood == 1) { gfx_rect(x - size / 2, my + 2, size, 2, HEX(0x1A1020)); }
    else smile(x, my - 1, size / 2, HEX(0x1A1020));
}

static void draw_customer(int x, int mood, int64_t now)
{
    int bob = (int)(sinf(now / 180.0f) * 2);
    int y = 112 + bob;   // the middle of the head
    uint16_t c = c16(cu.tint), cd = c16(mixc(cu.tint, 0x000000, 70)), cl = c16(mixc(cu.tint, 0xFFFFFF, 90));
    if (mood == 3) { c = c16(mixc(cu.tint, 0xFF2020, 120)); }
    switch (cu.kind)
    {
    case K_ROBOT:
        gfx_round_rect(x - 26, y + 20, 52, 50, 6, cd);
        gfx_round_rect(x - 24, y + 22, 48, 46, 5, c);
        gfx_round_rect(x - 10, y + 30, 20, 12, 3, HEX(0x1A2030));
        for (int k = 0; k < 3; k++) gfx_rect(x - 7 + k * 6, y + 34, 3, 4, ((now / 200 + k) % 3) ? HEX(0x40FF80) : HEX(0x205030));
        gfx_rect(x - 2, y - 36, 4, 12, HEX(0x8A96A4));
        gfx_circle(x, y - 38, 4, (now / 300) % 2 ? HEX(0xFF4040) : HEX(0x802020));
        gfx_round_rect(x - 24, y - 26, 48, 44, 6, cd);
        gfx_round_rect(x - 22, y - 24, 44, 40, 5, c);
        gfx_round_rect(x - 18, y - 16, 36, 26, 4, HEX(0x1A2030));
        if (mood == 4) eyes(x, y - 6, 9, 4, now, 0, 5);
        else
        {
            uint16_t ec = mood == 3 ? HEX(0xFF4040) : HEX(0x5AE0FF);
            int eh = mood == 2 ? 3 : 7;
            gfx_rect(x - 13, y - 9, 8, eh, ec);
            gfx_rect(x + 5, y - 9, 8, eh, ec);
        }
        for (int k = 0; k < 5; k++) gfx_rect(x - 10 + k * 5, y + 4, 3, mood == 3 ? 4 : 2, HEX(0x5AE0FF));
        break;
    case K_ALIEN:
        gfx_round_rect(x - 22, y + 18, 44, 50, 14, cd);
        gfx_round_rect(x - 20, y + 20, 40, 48, 12, c);
        for (int s = -1; s <= 1; s += 2)
        {
            gfx_rect(x + s * 12, y - 40, 2, 18, c);
            gfx_circle(x + s * 13, y - 42, 5, HEX(0xFFE066));
        }
        gfx_circle(x, y - 2, 28, cd);
        gfx_circle(x, y - 3, 26, c);
        gfx_circle(x - 8, y - 12, 6, cl);
        // three eyes
        if (mood == 4) eyes(x, y - 6, 11, 4, now, 0, 5);
        else
        {
            for (int k = -1; k <= 1; k++)
            {
                gfx_circle(x + k * 12, y - 6 - (k == 0 ? 6 : 0), 6, HEX(0x101010));
                gfx_circle(x + k * 12 + 2, y - 8 - (k == 0 ? 6 : 0), 2, HEX(0xFFFFFF));
            }
        }
        if (mood == 2 || mood == 4) smile(x, y + 12, 8, HEX(0x1A1020));
        else if (mood == 3) gfx_circle(x, y + 14, 5, HEX(0x1A1020));
        else gfx_rect(x - 5, y + 12, 10, 2, HEX(0x1A1020));
        break;
    case K_GHOST:
    {
        uint16_t g = mood == 3 ? HEX(0xFFC0C0) : HEX(0xF4F6FF);
        int gy = y + (int)(sinf(now / 300.0f) * 4);
        gfx_circle(x, gy - 4, 30, g);
        gfx_rect(x - 30, gy - 4, 60, 56, g);
        for (int k = 0; k < 5; k++) gfx_circle(x - 24 + k * 12, gy + 52, 6, HEX(0x3A2A50));   // wavy bottom
        gfx_circle(x - 12, gy - 6, 6, cl);
        face(x, gy - 6, mood, now, 9);
        if (mood == 0) gfx_circle(x, gy + 10, 5, HEX(0x1A1020));   // "oooh"
        break;
    }
    case K_CAT:
        gfx_round_rect(x - 24, y + 18, 48, 50, 16, cd);
        gfx_round_rect(x - 22, y + 20, 44, 48, 14, c);
        gfx_round_rect(x - 10, y + 26, 20, 30, 8, cl);
        for (int s = -1; s <= 1; s += 2)
        {
            gfx_triangle(x + s * 24, y - 30, x + s * 6, y - 20, x + s * 24, y - 6, cd);
            gfx_triangle(x + s * 20, y - 24, x + s * 10, y - 18, x + s * 20, y - 10, HEX(0xFF9AB8));
        }
        gfx_circle(x, y - 2, 25, cd);
        gfx_circle(x, y - 3, 23, c);
        face(x, y - 8, mood, now, 9);
        gfx_triangle(x - 3, y + 1, x + 3, y + 1, x, y + 4, HEX(0xFF6A9A));
        for (int s = -1; s <= 1; s += 2)
            for (int k = 0; k < 2; k++) gfx_rect(x + s * 12 + (s < 0 ? -14 : 0), y + 3 + k * 4, 14, 1, HEX(0xFFFFFF));
        break;
    case K_FROG:
        gfx_round_rect(x - 28, y + 14, 56, 54, 18, cd);
        gfx_round_rect(x - 26, y + 16, 52, 52, 16, c);
        gfx_round_rect(x - 16, y + 24, 32, 36, 12, cl);
        gfx_round_rect(x - 30, y - 18, 60, 36, 16, cd);
        gfx_round_rect(x - 28, y - 16, 56, 32, 14, c);
        for (int s = -1; s <= 1; s += 2) { gfx_circle(x + s * 16, y - 20, 11, cd); gfx_circle(x + s * 16, y - 21, 10, c); }
        eyes(x, y - 21, 16, mood, now, HEX(0xFFFFFF), 7);
        if (mood == 2 || mood == 4) smile(x, y + 2, 16, HEX(0x1A1020));
        else if (mood == 3) gfx_round_rect(x - 10, y + 2, 20, 8, 4, HEX(0x1A1020));
        else gfx_rect(x - 14, y + 4, 28, 2, HEX(0x1A1020));
        gfx_circle(x - 20, y + 2, 4, HEX(0xFF9AB8)); gfx_circle(x + 20, y + 2, 4, HEX(0xFF9AB8));
        break;
    case K_DINO:
        for (int k = 0; k < 4; k++) gfx_triangle(x + 14 + k * 4, y - 20 + k * 14, x + 26 + k * 4, y - 14 + k * 14, x + 14 + k * 4, y - 6 + k * 14, HEX(0xFFB454));
        gfx_round_rect(x - 22, y + 14, 44, 54, 14, cd);
        gfx_round_rect(x - 20, y + 16, 40, 52, 12, c);
        gfx_round_rect(x - 12, y + 24, 24, 38, 8, cl);
        gfx_round_rect(x - 34, y - 22, 54, 38, 16, cd);
        gfx_round_rect(x - 32, y - 20, 50, 34, 14, c);
        gfx_circle(x - 26, y - 6, 2, HEX(0x1A1020)); gfx_circle(x - 18, y - 6, 2, HEX(0x1A1020));   // nose
        eyes(x + 2, y - 10, 0, mood, now, HEX(0xFFFFFF), 6);
        if (mood == 2 || mood == 4) { smile(x - 12, y + 4, 12, HEX(0x1A1020)); for (int k = 0; k < 3; k++) gfx_triangle(x - 22 + k * 8, y + 5, x - 18 + k * 8, y + 5, x - 20 + k * 8, y + 9, HEX(0xFFFFFF)); }
        else if (mood == 3) gfx_round_rect(x - 24, y + 2, 26, 9, 4, HEX(0x1A1020));
        else gfx_rect(x - 24, y + 5, 24, 2, HEX(0x1A1020));
        break;
    case K_SLIME:
    {
        int sq = (int)(sinf(now / 220.0f) * 3);
        gfx_circle(x, y + 30 + sq, 36 - sq, cd);
        gfx_circle(x, y + 30 + sq, 34 - sq, c);
        gfx_rect(x - 36, y + 34, 72, 40, c);
        gfx_circle(x - 14, y + 12, 8, cl);
        gfx_circle(x - 18, y + 8, 3, HEX(0xFFFFFF));
        for (int k = 0; k < 3; k++) gfx_circle(x - 20 + k * 20, y + 66, 6, cd);
        face(x + 4, y + 26, mood, now, 10);
        break;
    }
    case K_WIZARD:
    {
        uint16_t hc = c16(cu.hat);
        gfx_round_rect(x - 28, y + 18, 56, 52, 10, hc);
        for (int k = 0; k < 4; k++) gfx_circle(x - 18 + k * 12, y + 40 + (k % 2) * 12, 2, HEX(0xFFE066));
        gfx_circle(x, y, 22, HEX(0xF2C8A0));
        // beard
        gfx_triangle(x - 22, y + 4, x + 22, y + 4, x, y + 46, HEX(0xF0F0F0));
        gfx_circle(x, y + 12, 16, HEX(0xF0F0F0));
        face(x, y - 4, mood, now, 8);
        // the hat
        gfx_triangle(x - 30, y - 14, x + 30, y - 14, x + 8, y - 62, hc);
        gfx_round_rect(x - 34, y - 18, 68, 8, 4, c16(mixc(cu.hat, 0x000000, 80)));
        gfx_text(x - 4, y - 44, "\xE2\x98\x85", F_SMALL, HEX(0xFFE066), 0);
        break;
    }
    case K_PENGUIN:
        gfx_round_rect(x - 26, y - 26, 52, 96, 24, HEX(0x1A2030));
        gfx_round_rect(x - 18, y - 6, 36, 76, 18, HEX(0xF4F6FF));
        gfx_circle(x, y - 4, 18, HEX(0xF4F6FF));
        face(x, y - 8, mood, now, 8);
        gfx_triangle(x - 6, y - 2, x + 6, y - 2, x, y + 6, HEX(0xFF9A2A));
        gfx_round_rect(x - 22, y + 30, 44, 8, 4, c16(cu.hat));   // a scarf
        gfx_rect(x + 10, y + 34, 8, 20, c16(cu.hat));
        break;
    case K_OCTO:
        for (int k = 0; k < 6; k++)
        {
            int tx = x - 30 + k * 12, wig = (int)(sinf(now / 150.0f + k) * 4);
            gfx_round_rect(tx + wig, y + 16, 10, 54, 5, k % 2 ? cd : c);
        }
        gfx_circle(x, y - 4, 30, cd);
        gfx_circle(x, y - 5, 28, c);
        gfx_circle(x - 10, y - 18, 7, cl);
        face(x, y - 2, mood, now, 10);
        break;
    case K_MONSTER:
        for (int k = 0; k < 10; k++) gfx_circle(x - 27 + k * 6, y + 18 + (k % 2) * 3, 6, cd);   // fur
        gfx_round_rect(x - 30, y + 18, 60, 52, 12, c);
        for (int s = -1; s <= 1; s += 2) gfx_triangle(x + s * 14, y - 30, x + s * 24, y - 18, x + s * 8, y - 20, HEX(0xFFF0D0));   // horns
        for (int k = 0; k < 12; k++) gfx_circle(x - 26 + k * 5, y - 20 + (k % 2) * 3, 6, cd);
        gfx_round_rect(x - 30, y - 22, 60, 46, 14, c);
        // one big eye
        if (mood == 4) eyes(x, y - 6, 0, 4, now, 0, 10);
        else
        {
            gfx_circle(x, y - 6, 12, HEX(0xFFFFFF));
            gfx_circle(x + (mood == 1 ? -4 : 0), y - 5, 6, HEX(0x1A1020));
            gfx_circle(x - 2, y - 8, 2, HEX(0xFFFFFF));
            if (mood == 3) gfx_rect(x - 14, y - 20, 28, 4, HEX(0x1A1020));
        }
        if (mood == 2 || mood == 4) smile(x, y + 10, 12, HEX(0x1A1020));
        else gfx_round_rect(x - 12, y + 10, 24, mood == 3 ? 10 : 5, 2, HEX(0x1A1020));
        gfx_triangle(x - 8, y + 10, x - 4, y + 10, x - 6, y + 15, HEX(0xFFFFFF));
        gfx_triangle(x + 4, y + 10, x + 8, y + 10, x + 6, y + 15, HEX(0xFFFFFF));
        break;
    default:   // K_BUNNY
        for (int s = -1; s <= 1; s += 2)
        {
            int ear = mood == 1 || mood == 3 ? 10 : 0;   // sad / angry: ears down a bit
            gfx_round_rect(x + s * 10 - 6 + s * ear / 2, y - 56 + ear, 12, 40, 6, cd);
            gfx_round_rect(x + s * 10 - 3 + s * ear / 2, y - 50 + ear, 6, 30, 3, HEX(0xFF9AB8));
        }
        gfx_round_rect(x - 22, y + 18, 44, 50, 16, cd);
        gfx_round_rect(x - 20, y + 20, 40, 48, 14, c);
        gfx_circle(x, y, 24, cd);
        gfx_circle(x, y - 1, 22, c);
        face(x, y - 6, mood, now, 9);
        gfx_circle(x, y + 2, 3, HEX(0xFF6A9A));
        gfx_rect(x - 2, y + 8, 2, 4, HEX(0xFFFFFF)); gfx_rect(x + 1, y + 8, 2, 4, HEX(0xFFFFFF));
        break;
    }
    if (mood == 1 && (now / 400) % 2) gfx_circle(x + 26, y - 18, 4, HEX(0x7ACBFF));   // sweat drop
}

// ---------------------------------------------------------------- the speech bubble + HUD

static void bubble(int x, int y, int w, const char *t1, const char *t2, unsigned dot)
{
    gfx_round_rect(x, y, w, t2 ? 34 : 20, 9, HEX(0xFFFFFF));
    gfx_triangle(x + w - 40, y + (t2 ? 33 : 19), x + w - 26, y + (t2 ? 33 : 19), x + w - 34, y + (t2 ? 42 : 28), HEX(0xFFFFFF));
    int tx = x + 8;
    if (dot) { gfx_round_rect(tx, y + 4, 8, 12, 2, c16(dot)); tx += 12; }
    gfx_text(tx, y + 3, t1, F_BOLD_S, HEX(0x22283A), w - (tx - x) - 6);
    if (t2) gfx_text(x + 8, y + 18, t2, F_SMALL, HEX(0x6A6A80), w - 14);
}

static void draw_hud(void)
{
    gfx_rect(0, 0, SCREEN_W, 16, HEX(0x150C28));
    char t[40];
    snprintf(t, sizeof(t), "DAY %d", day);
    gfx_text(4, 1, t, F_BOLD_S, HEX(0xFFD45A), 0);
    for (int i = 0; i < max_hearts; i++)
    {
        int hx = 56 + i * 13;
        uint16_t hc = i < hearts ? HEX(0xFF4A6A) : HEX(0x4A3A5A);
        gfx_circle(hx, 6, 3, hc); gfx_circle(hx + 5, 6, 3, hc);
        gfx_triangle(hx - 3, 7, hx + 8, 7, hx + 2, 13, hc);
    }
    snprintf(t, sizeof(t), "%d left", day_left);
    gfx_text(124, 2, t, F_SMALL, HEX(0xB8A8E0), 0);
    snprintf(t, sizeof(t), "%d", score);
    gfx_text(186, 1, t, F_BOLD_S, HEX(0xFFFFFF), 0);
    gfx_circle(262, 8, 5, HEX(0xFFC830));
    gfx_circle(262, 8, 3, HEX(0xFFE680));
    snprintf(t, sizeof(t), "%d", coins);
    gfx_text(270, 1, t, F_BOLD_S, HEX(0xFFD45A), 0);
    if (combo >= 2)
    {
        snprintf(t, sizeof(t), "x%d", combo);
        gfx_text(232, 1, t, F_BOLD_S, HEX(0xFF7AE0), 0);
    }
}

// a bell on the counter: tap it to serve
static void draw_bell(bool pressed)
{
    int y = BELL_Y + (pressed ? 2 : 0);
    gfx_round_rect(BELL_X - 14, COUNTER_Y - 4, 28, 5, 2, HEX(0x8A6A3A));
    gfx_circle(BELL_X, y + 2, 11, HEX(0xD8A830));
    gfx_rect(BELL_X - 11, y + 2, 23, 6, HEX(0xD8A830));
    gfx_circle(BELL_X - 4, y - 3, 3, HEX(0xFFE890));
    gfx_rect(BELL_X - 1, y - 12, 3, 4, HEX(0xB08020));
}

// ---------------------------------------------------------------- serving

static void give_result(int r)
{
    rating = r;
    int pts = 0, tip = 0;
    switch (r)
    {
    case R_PERFECT: combo++; perfects++; pts = 100 + (combo - 1) * 25; tip = 5 + (combo > 1 ? combo - 1 : 0); break;
    case R_GREAT:   combo = 0; pts = 60; tip = 3; break;
    case R_CLOSE:   combo = 0; pts = 30; tip = 1; break;
    default:        combo = 0; hearts--; break;
    }
    int speed_bonus = r <= R_CLOSE ? (int)(cu.patience / cu.patience_max * 20) : 0;
    pts += speed_bonus;
    score += pts;
    coins += tip;
    last_points = pts;
    if (r <= R_CLOSE) served++;
    day_left--;
    state = r == R_SLOW ? S_REACT : S_SLIDE;
    state_t = 0;
    fx_hum(0, 0, 0, 0);
    if (r == R_PERFECT)
    {
        freeze_until = millis() + 380;
        flash_until = millis() + 90;
        fx_playv(FX_DING, 1, 1);
        fx_playv(FX_DING, 0.9f, 1.26f);
        fx_playv(FX_DING, 0.9f, 1.5f);
        fx_playv(FX_SPARK, 0.6f, 1);
        int gy = GLASS_BOT - (int)((liq + foam) * GLASS_H / 100);
        for (int i = 0; i < 34; i++)
        {
            float a = frand(0, 6.283f), sp = frand(50, 190);
            static const unsigned SC[] = {0xFFE066, 0xFF7AE0, 0x5AE0FF, 0xFFFFFF, 0x7CFF9A};
            spawn(GLASS_X0 + GLASS_W / 2, gy, cosf(a) * sp, sinf(a) * sp - 60, frand(0.6f, 1.2f), c16(SC[rnd(5)]), 1);
        }
    }
    else if (r <= R_CLOSE) { fx_playv(FX_MATCH, 0.8f, r == R_GREAT ? 1.2f : 1); }
    else fx_playv(FX_BAD, 1, 1);
}

static void serve(void)
{
    float lvl = liq + foam, d = lvl - cu.target;
    int r;
    if (spilled) r = R_SPILL;
    else if (fabsf(d) <= 2.0f) r = R_PERFECT;
    else if (fabsf(d) <= 5.0f) r = R_GREAT;
    else if (fabsf(d) <= 10.0f) r = R_CLOSE;
    else r = d < 0 ? R_LITTLE : R_MUCH;
    if (lvl < 3) r = R_LITTLE;
    fx_playv(FX_CLICK, 1, 0.6f);
    give_result(r);
}

// ---------------------------------------------------------------- between days: the shop

static void draw_card_bg(void)
{
    gfx_clear(HEX(0x2A1A4A));
    for (int y = 0; y < SCREEN_H; y += 8) gfx_rect(0, y, SCREEN_W, 4, HEX(0x301E54));
}

// true = go on, false = quit
static bool shop(void)
{
    static const char *const NAME[4] = {"Turbo crank", "Calm foam", "Free snacks", "Extra heart"};
    static const char *const ABOUT[4] = {"pour 20% faster", "25% less foam", "customers wait 3 s longer", "one more life (max 5)"};
    int sel = 0;
    fx_playv(FX_DING, 0.7f, 0.8f);
    while (1)
    {
        int *lv[4] = {&up_speed, &up_foam, &up_wait, &up_heart};
        draw_card_bg();
        char t[64];
        snprintf(t, sizeof(t), "DAY %d DONE!", day);
        gfx_text_big(SCREEN_W / 2 - gfx_text_width(t, F_BOLD), 6, t, F_BOLD, HEX(0xFFD45A), 2);
        snprintf(t, sizeof(t), "Score %d    Perfects %d    Served %d", score, perfects, served);
        gfx_text_center(SCREEN_W / 2, 40, t, F_SMALL, HEX(0xD8CCF0));
        gfx_circle(122, 66, 6, HEX(0xFFC830));
        snprintf(t, sizeof(t), "%d coins to spend", coins);
        gfx_text(132, 58, t, F_BOLD_S, HEX(0xFFD45A), 0);
        for (int i = 0; i < 5; i++)
        {
            int y = 80 + i * 28;
            bool s = i == sel;
            gfx_round_rect(10, y, SCREEN_W - 20, 25, 8, s ? HEX(0xFFD45A) : HEX(0x3A2766));
            uint16_t fg = s ? HEX(0x1E1436) : HEX(0xFFFFFF);
            if (i == 4) { snprintf(t, sizeof(t), "Open the bar: DAY %d  >", day + 1); gfx_text_center(SCREEN_W / 2, y + 5, t, F_BOLD_S, s ? fg : HEX(0x7CE0A0)); continue; }
            int max = i == 3 ? 2 : 3, cost = 12 + *lv[i] * 12;
            gfx_text(18, y + 1, NAME[i], F_BOLD_S, fg, 0);
            gfx_text(18, y + 13, ABOUT[i], F_SMALL, s ? HEX(0x4A3A6A) : HEX(0xB8A8E0), 180);
            for (int k = 0; k < max; k++) gfx_circle(214 + k * 10, y + 12, 3, k < *lv[i] ? (s ? fg : HEX(0x7CE0A0)) : HEX(0x6A5A8A));
            if (*lv[i] >= max) gfx_text(250, y + 6, "MAX", F_BOLD_S, fg, 0);
            else { snprintf(t, sizeof(t), "%d", cost); gfx_circle(256, y + 12, 5, HEX(0xFFC830)); gfx_text(264, y + 6, t, F_BOLD_S, coins >= cost ? fg : HEX(0xFF7A7A), 0); }
        }
        gfx_text_center(SCREEN_W / 2, SCREEN_H - 14, "click: buy / go    #: quit", F_SMALL, HEX(0xB8A8E0));
        game_frame();
        input_event_t ev = game_input();
        int tx, ty;
        if (touch_tap(&tx, &ty) && ty >= 80 && ty < 80 + 5 * 28) { sel = (ty - 80) / 28; ev = EV_SELECT; }
        if (ev == EV_UP && sel > 0) { sel--; fx_play(FX_CLICK); }
        if (ev == EV_DOWN && sel < 4) { sel++; fx_play(FX_CLICK); }
        if (ev == EV_SELECT_LONG) return false;
        if (ev == EV_SELECT)
        {
            if (sel == 4) return true;
            int max = sel == 3 ? 2 : 3, cost = 12 + *lv[sel] * 12;
            if (*lv[sel] < max && coins >= cost)
            {
                coins -= cost;
                (*lv[sel])++;
                if (sel == 3) { max_hearts++; hearts++; }
                fx_playv(FX_DING, 1, 1.5f);
                fx_playv(FX_MATCH, 0.6f, 1);
            }
            else fx_play(FX_BAD);
        }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}

// ---------------------------------------------------------------- the game

static void reset_game(void)
{
    day = 1;
    max_hearts = hearts = 3;
    score = coins = combo = perfects = served = 0;
    up_speed = up_foam = up_wait = up_heart = 0;
    memset(parts, 0, sizeof(parts));
    start_day();
}

static void day_card(void)
{
    draw_card_bg();
    char t[32];
    snprintf(t, sizeof(t), "DAY %d", day);
    gfx_text_big(SCREEN_W / 2 - gfx_text_width(t, F_BOLD) * 3 / 2, 70, t, F_BOLD, HEX(0xFFD45A), 3);
    snprintf(t, sizeof(t), "%d thirsty customers", 4 + day);
    gfx_text_center(SCREEN_W / 2, 126, t, F_NORMAL, HEX(0xFFFFFF));
    if (day > 1 && 2 + day - 1 <= DRINK_N)
    {
        snprintf(t, sizeof(t), "New drink: %s!", DRINKS[day].name);
        gfx_text_center(SCREEN_W / 2, 150, t, F_BOLD_S, c16(DRINKS[day].col));
    }
    gfx_text_center(SCREEN_W / 2, 196, "turn the stick in circles to pour", F_SMALL, HEX(0xB8A8E0));
    game_frame();
    fx_playv(FX_SWOOSH, 0.7f, 1);
    for (int i = 0; i < 120; i++) { game_input(); vTaskDelay(pdMS_TO_TICKS(10)); }
}

void game_fizz(void)
{
    int best = score_load("fizz", 0);
    fx_start();
    reset_game();
    day_card();
    float crank_prev = 0, splash_t = 0;
    bool crank_valid = false, prev_serve = true;
    int64_t last = millis();
    while (1)
    {
        int64_t now = millis();
        float dt = (now - last) / 1000.0f;
        if (dt > 0.05f) dt = 0.05f;
        last = now;
        input_event_t ev = game_input();
        if (ev == EV_SELECT_LONG)
        {
            fx_hum(0, 0, 0, 0);
            pause_result_t pr = game_pause_menu("FIZZ TAP");
            if (pr == PAUSE_QUIT) break;
            if (pr == PAUSE_RESTART) { reset_game(); day_card(); }
            last = millis();
            continue;
        }
        bool frozen = now < freeze_until;
        if (frozen) dt = 0;

        // ---- the crank: the joystick going round
        int jx = input_joy_x(), jy = input_stick_y();
        float rad = sqrtf((float)(jx * jx + jy * jy)), inst = 0;
        if (rad > 55)
        {
            float a = atan2f((float)jy, (float)jx);
            if (crank_valid)
            {
                float d = a - crank_prev;
                if (d > (float)M_PI) d -= 2 * (float)M_PI;
                if (d < -(float)M_PI) d += 2 * (float)M_PI;
                if (fabsf(d) > 0.02f) { crank_ang += d; if (dt > 0) inst = fabsf(d) / dt; }
            }
            crank_prev = a;
            crank_valid = true;
        }
        else crank_valid = false;
        crank_speed = crank_speed * 0.8f + inst * 0.2f;
        if (inst == 0) crank_speed *= 0.85f;

        // ---- buttons + touch
        bool serve_btn = input_btn(BTN_B) || input_btn(BTN_GPIO3) || (input_btn(BTN_CLICK) && rad < 40);
        int tx, ty;
        bool touching = touch_read(&tx, &ty);
        if (touching && tx >= BELL_X - 22 && tx <= BELL_X + 22 && ty >= BELL_Y - 24 && ty < COUNTER_Y + 12) serve_btn = true;
        bool serve_edge = serve_btn && !prev_serve;
        prev_serve = serve_btn;
        bool slow_pour = input_btn(BTN_A) || (touching && tx < 140 && ty < COUNTER_Y && tx > 30);
        float want_tilt = input_btn(BTN_SELECT) ? 1 : 0;
        if (mpu_ready()) { float mx, my; mpu_tilt(&mx, &my); float m = fabsf(mx) * 2.5f; if (m > want_tilt) want_tilt = m > 1 ? 1 : m; }
        tilt += (want_tilt - tilt) * (dt * 8 > 1 ? 1 : dt * 8);

        // ---- the drink
        const drink_t *d = &DRINKS[cu.drink];
        pour_rate = 0;
        if (state == S_POUR && !frozen)
        {
            float turns = crank_speed / (2 * (float)M_PI);
            if (turns > 2.4f) turns = 2.4f;
            float speed = d->speed * (1 + up_speed * 0.2f);
            pour_rate = turns * 26 * speed;
            if (slow_pour && pour_rate < 13 * speed) pour_rate = 13 * speed;
            if (pour_rate < 1.5f) pour_rate = 0;
            float fs = d->foam * (1 - up_foam * 0.25f) * (1 - 0.75f * tilt);
            liq += pour_rate * dt * (1 - fs);
            foam += pour_rate * dt * fs * 2.4f;
            float settle = foam * 0.4f * dt;    // the foam sinks
            foam -= settle;
            liq += settle * 0.3f;
            if (liq + foam > 100)
            {
                if (!spilled) fx_playv(FX_SPLASH, 1, 1);
                spilled = true;
                float over = liq + foam - 100;
                if (foam > over) foam -= over; else { liq -= over - foam; foam = 0; }
                if (rnd(3) == 0) spawn(GLASS_X0 + (rnd(2) ? -3 : GLASS_W + 2), GLASS_BOT - GLASS_H, frand(-10, 10), 20, 1.2f, c16(d->col), 2);
            }
            // pouring sounds: a rising tone (the glass fills up) + splashy noise
            if (pour_rate > 0)
            {
                fx_hum(0, 160 + (liq + foam) * 4.5f, 0.05f + pour_rate * 0.001f, 0);
                splash_t -= dt;
                if (splash_t <= 0) { fx_playv(FX_SPLASH, 0.15f + pour_rate * 0.006f, frand(0.9f, 1.3f)); splash_t = 0.22f; }
                if (rnd(2) == 0) spawn(GLASS_X0 + 6 + rnd(GLASS_W - 12), GLASS_BOT - 2, 0, -frand(20, 50), 0.8f, c16(mixc(d->col, 0xFFFFFF, 140)), 5);
            }
            else fx_hum(0, 0, 0, 0);
            if (foam > 8 && rnd(25) == 0) fx_playv(FX_SIZZLE, 0.12f, 1);
            cu.patience -= dt;
            if (cu.patience <= 0) { cu.patience = 0; give_result(R_SLOW); }
            else if (serve_edge) serve();
        }
        else if (state == S_POUR) { /* frozen */ }
        else
        {
            // foam still settles while it slides / waits
            float settle = foam * 0.4f * dt;
            foam -= settle;
            liq += settle * 0.3f;
        }

        // ---- the customer comes, gets the drink, goes
        state_t += dt;
        switch (state)
        {
        case S_WALKIN:
            cu.x += (CUST_X - cu.x) * (dt * 6 > 1 ? 1 : dt * 6);
            if (state_t > 0.7f) { cu.x = CUST_X; state = S_POUR; state_t = 0; fx_playv(FX_POP, 0.5f, frand(0.7f, 1.6f)); }
            break;
        case S_SLIDE:
            glass_x += 340 * dt;
            if (glass_x > CUST_X - 40) { glass_x = CUST_X - 40; state = S_REACT; state_t = 0; }
            break;
        case S_REACT:
            if (state_t > 0.05f && state_t - dt <= 0.05f)
            {
                if (rating <= R_CLOSE)
                {
                    fx_playv(FX_DING, 0.6f, 2);   // the cash register
                    fx_playv(FX_DING, 0.6f, 2.5f);
                    for (int i = 0; i < 6; i++) spawn(cu.x + frand(-20, 20), 90, frand(-20, 20), -frand(30, 60), 1.4f, HEX(0xFF5A8A), 3);
                }
                else for (int i = 0; i < 8; i++) spawn(cu.x + frand(-20, 20), 78, frand(-15, 15), -frand(20, 50), 1.2f, HEX(0xD8D8E0), 4);
            }
            if (state_t > (rating == R_PERFECT ? 2.0f : 1.5f)) { state = S_WALKOUT; state_t = 0; fx_playv(FX_STEP, 0.6f, 1.2f); }
            break;
        case S_WALKOUT:
            cu.x += 260 * dt;
            if (cu.x > 380)
            {
                if (hearts <= 0)
                {
                    fx_hum(0, 0, 0, 0);
                    bool nb = score > best;
                    if (nb) { best = score; score_save("fizz", best); }
                    char l1[48], l2[48];
                    snprintf(l1, sizeof(l1), "Score %d   (best %d)", score, best);
                    snprintf(l2, sizeof(l2), "Day %d   Perfects %d   Served %d", day, perfects, served);
                    fx_stop();
                    bool again = game_over_panel("THE BAR IS CLOSED!", l1, l2, nb);
                    if (!again) return;
                    fx_start();
                    reset_game();
                    day_card();
                    last = millis();
                    continue;
                }
                if (day_left <= 0)
                {
                    if (score > best) { best = score; score_save("fizz", best); }
                    if (!shop()) goto quit;
                    day++;
                    start_day();
                    day_card();
                    last = millis();
                    continue;
                }
                new_customer();
            }
            break;
        }

        // ---- particles
        for (int i = 0; i < PARTS; i++)
        {
            part_t *p = &parts[i];
            if (p->life <= 0) continue;
            p->life -= dt;
            p->x += p->vx * dt;
            p->y += p->vy * dt;
            if (p->kind == 1 || p->kind == 2) p->vy += 240 * dt;
            if (p->kind == 5 && p->y < GLASS_BOT - (liq * GLASS_H / 100)) p->life = 0;   // a bubble reached the top
        }

        // ---- draw
        draw_room(now);
        draw_machine();
        if (state == S_WALKIN || state == S_POUR) draw_glass(glass_x, now, true);
        // the stream from the nozzle
        if (pour_rate > 0 && state == S_POUR)
        {
            int top = GLASS_BOT - (int)((liq + foam) * GLASS_H / 100);
            int w = 2 + (int)(pour_rate / 12);
            int wig = (int)(sinf(now / 40.0f) * 1);
            gfx_rect(NOZZLE_X - w / 2 + wig, NOZZLE_Y, w, top - NOZZLE_Y, c16(d->col));
            gfx_rect(NOZZLE_X - w / 2 + wig, NOZZLE_Y, 1, top - NOZZLE_Y, c16(mixc(d->col, 0xFFFFFF, 120)));
        }
        int mood = 0;
        if (state == S_POUR && cu.patience < cu.patience_max * 0.35f) mood = 1;
        if (state == S_REACT || state == S_WALKOUT) mood = rating == R_PERFECT ? 4 : rating <= R_CLOSE ? 2 : 3;
        draw_customer((int)cu.x, mood, now);
        // the counter goes over the customer's legs (drawn again, only the front)
        gfx_rect(160, COUNTER_Y, SCREEN_W - 160, 8, HEX(0xC88A4A));
        gfx_rect(160, COUNTER_Y, SCREEN_W - 160, 2, HEX(0xF0B878));
        gfx_rect(160, COUNTER_Y + 8, SCREEN_W - 160, SCREEN_H - COUNTER_Y - 8, HEX(0x7A4A24));
        for (int x = 160; x < SCREEN_W; x += 40) gfx_rect(x, COUNTER_Y + 8, 2, SCREEN_H - COUNTER_Y - 8, HEX(0x5A3418));
        gfx_rect(160, COUNTER_Y + 8, SCREEN_W - 160, 2, HEX(0x4A2A10));
        draw_bell(serve_btn && state == S_POUR);
        if (state == S_SLIDE || (state == S_REACT && rating <= R_CLOSE)) draw_glass(glass_x, now, false);
        // what the customer says
        if (state == S_POUR || (state == S_WALKIN && state_t > 0.4f))
        {
            char t2[48];
            snprintf(t2, sizeof(t2), "%s - fill to the line!", cu.name);
            bubble(168, 46, 148, cu.say, t2, d->col);
            // patience
            float p = cu.patience / cu.patience_max;
            gfx_round_rect(200, 21, 104, 7, 3, HEX(0x150C28));
            gfx_round_rect(202, 22, (int)(100 * p), 5, 2, p > 0.5f ? HEX(0x55DB9A) : p > 0.25f ? HEX(0xFFB454) : HEX(0xFF5A5A));
        }
        if (state == S_REACT)
        {
            const char *say = rating == R_PERFECT ? KIND_PERFECT[cu.kind] : rating == R_GREAT ? "Great, thanks!" : rating == R_CLOSE ? "Close enough!" :
                              rating == R_LITTLE ? "That's half empty!" : rating == R_MUCH ? "Way too much!" : rating == R_SPILL ? "It's all sticky!" : "Too slow! Bye!";
            bubble(168, 46, 148, say, NULL, 0);
        }
        // particles on top
        for (int i = 0; i < PARTS; i++)
        {
            part_t *p = &parts[i];
            if (p->life <= 0) continue;
            int x = (int)p->x, y = (int)p->y;
            switch (p->kind)
            {
            case 1: gfx_rect(x - 1, y - 3, 3, 7, p->c); gfx_rect(x - 3, y - 1, 7, 3, p->c); break;
            case 3: gfx_circle(x - 2, y, 3, p->c); gfx_circle(x + 2, y, 3, p->c); gfx_triangle(x - 5, y + 1, x + 5, y + 1, x, y + 6, p->c); break;
            case 4: gfx_circle(x, y, 3 + (int)((1.2f - p->life) * 4), p->c); break;
            case 5: gfx_circle(x, y, 1, p->c); break;
            default: gfx_rect(x, y, 3, 3, p->c); break;
            }
        }
        // the result, big
        if (state == S_SLIDE || state == S_REACT)
        {
            const char *t = RATE_TXT[rating];
            int sc = rating == R_PERFECT ? 2 : 1;
            int tw = gfx_text_width(t, F_BOLD) * sc;
            int ty = rating == R_PERFECT ? 80 : 92;
            static const unsigned RB[] = {0xFF5A5A, 0xFFB454, 0xFFE066, 0x7CFF9A, 0x5AE0FF, 0xB98CFF};
            unsigned col = rating == R_PERFECT ? RB[(now / 70) % 6] : rating <= R_CLOSE ? 0x7CFF9A : 0xFF6A6A;
            int bx = 92 - tw / 2;
            if (bx < 4) bx = 4;
            gfx_round_rect(bx - 8, ty - 4, tw + 16, 18 * sc + 8, 10, HEX(0x150C28));
            if (sc == 2) gfx_text_big(bx, ty, t, F_BOLD, c16(col), 2);
            else gfx_text(bx, ty, t, F_BOLD, c16(col), 0);
            if (last_points > 0)
            {
                char pt[24];
                if (combo >= 2 && rating == R_PERFECT) snprintf(pt, sizeof(pt), "+%d   COMBO x%d!", last_points, combo);
                else snprintf(pt, sizeof(pt), "+%d", last_points);
                gfx_text_center(92, ty + 18 * sc + 8, pt, F_BOLD_S, HEX(0xFFD45A));
            }
        }
        draw_hud();
        if (now < flash_until) gfx_rect(0, 16, SCREEN_W, SCREEN_H - 16, HEX(0xFFFFFF));
        game_frame();
        vTaskDelay(pdMS_TO_TICKS(4));
    }
quit:
    fx_hum(0, 0, 0, 0);
    fx_stop();
}
