// World Clock: a map with day and night (where the sun is right now), and the time in the cities you choose.
// Up / down = another city, A = put another city there, D = the big clock of one city, B = back.
#include "station.h"
#include "sfx.h"
#include "flags.h"
#include "worldmap.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"

#define BLUE HEX(0x5AA9FF)
#define SLOTS 5
static uint8_t slot[SLOTS] = {46, 45, 22, 1, 4};     // numbers in countries[]: New York side, London, Tokyo, Canberra, Brasilia

static const char *flag_of(int i)                    // the same order as countries[] (config.c)
{
    static const char CC[][3] = {"AR", "AU", "AT", "BE", "BR", "CA", "CN", "CD", "HR", "CZ", "DK", "EG", "FI", "FR", "DE", "GR", "HU", "IS",
                                 "IN", "ID", "IE", "IT", "JP", "KE", "LU", "MX", "MA", "NL", "NZ", "NG", "NO", "PL", "PT", "RO", "RU", "SA",
                                 "ZA", "KR", "ES", "SE", "CH", "TH", "TR", "UA", "AE", "GB", "US"};
    return i >= 0 && i < (int)(sizeof(CC) / 3) ? CC[i] : "";
}

static void time_at(const char *tz, struct tm *out)
{
    time_t t = time(NULL);
    setenv("TZ", tz, 1);
    tzset();
    localtime_r(&t, out);
    setenv("TZ", country_current()->tz, 1);
    tzset();
}

static void load(void)
{
    nvs_handle_t h;
    size_t n = sizeof(slot);
    if (nvs_open("world", NVS_READONLY, &h) == ESP_OK) { nvs_get_blob(h, "slots", slot, &n); nvs_close(h); }
    for (int i = 0; i < SLOTS; i++) if (slot[i] >= country_count) slot[i] = i;
}
static void save(void)
{
    nvs_handle_t h;
    if (nvs_open("world", NVS_READWRITE, &h) == ESP_OK) { nvs_set_blob(h, "slots", slot, sizeof(slot)); nvs_commit(h); nvs_close(h); }
}

static void clock_text(char *o, int len, const struct tm *t)
{
    if (cfg.clock12) snprintf(o, len, "%d:%02d %s", t->tm_hour % 12 ? t->tm_hour % 12 : 12, t->tm_min, t->tm_hour < 12 ? "am" : "pm");
    else snprintf(o, len, "%02d:%02d", t->tm_hour, t->tm_min);
}

#define MX 0
#define MY 23
static void spot(float lat, float lon, int *x, int *y)
{
    *x = MX + (int)((lon + 180) * 320 / 360);
    *y = MY + (int)((83 - lat) * 126 / 140);
}

static void draw_map(void)
{
    // where the sun stands right above the ground (good to about a degree)
    time_t t = time(NULL);
    struct tm g;
    gmtime_r(&t, &g);
    float decl = -23.44f * cosf(6.28318f * (g.tm_yday + 10) / 365) * 0.0174533f;
    float noon = (12 - g.tm_hour - g.tm_min / 60.0f) * 15;             // the longitude where it is noon
    float sd = sinf(decl), cd = cosf(decl);
    static EXT_RAM_BSS_ATTR float cl[160];
    for (int i = 0; i < 160; i++) cl[i] = cosf((-180 + (i + 0.5f) * 2.25f - noon) * 0.0174533f);
    uint16_t sea[3] = {HEX(0x1B4F86), HEX(0x163A63), HEX(0x0D1C33)}, land[3] = {HEX(0x58B368), HEX(0x3B7A52), HEX(0x22463C)};
    for (int y = 0; y < 126; y++)
    {
        int j = y * 80 / 126;
        float lat = (83 - (y + 0.5f) * 140 / 126) * 0.0174533f, a = sinf(lat) * sd, b = cosf(lat) * cd;
        int run = 0, was = -1;
        for (int i = 0; i <= 160; i++)
        {
            int c = -2;
            if (i < 160)
            {
                float h = a + b * cl[i];                                 // how high the sun is: day, dusk, night
                c = (h > 0.0f ? 0 : h > -0.2f ? 1 : 2) + (WORLD[j][i / 8] >> (7 - i % 8) & 1) * 3;
            }
            if (c == was) continue;
            if (was >= 0) gfx_rect(MX + run * 2, MY + y, (i - run) * 2, 1, was >= 3 ? land[was - 3] : sea[was]);
            run = i;
            was = c;
        }
    }
    int sx, sy;
    while (noon > 180) noon -= 360;
    while (noon < -180) noon += 360;
    spot(decl * 57.3f, noon, &sx, &sy);
    gfx_circle(sx, sy, 6, HEX(0xFFB020));
    gfx_circle(sx, sy, 4, HEX(0xFFE680));
}

static int pick(int now)                             // choose a city from the list
{
    int sel = now, top = 0;
    const int ROWS = 8, RH = 23;
    while (1)
    {
        if (sel < top) top = sel;
        if (sel >= top + ROWS) top = sel - ROWS + 1;
        gfx_clear(C_BG);
        draw_header("WHICH CITY?", BLUE);
        for (int r = 0; r < ROWS && top + r < country_count; r++)
        {
            int i = top + r, y = 28 + r * RH;
            bool hl = i == sel;
            if (hl) gfx_round_rect(6, y, SCREEN_W - 18, RH - 2, 8, C_ACCENT);
            flag_draw(flag_of(i), 14, y + 3);
            gfx_text(42, y + 2, countries[i].city, F_NORMAL, hl ? C_SEL_TEXT : C_TEXT, 140);
            gfx_text(SCREEN_W - 26 - gfx_text_width(countries[i].name, F_SMALL), y + 4, countries[i].name, F_SMALL, hl ? C_SEL_TEXT : C_MUTED, 0);
        }
        int bh = 184 * ROWS / country_count;
        gfx_round_rect(SCREEN_W - 7, 28, 4, 184, 2, C_LINE);
        gfx_round_rect(SCREEN_W - 7, 28 + (184 - bh) * sel / (country_count - 1), 4, bh, 2, BLUE);
        draw_footer("A or tap: this one   < >: page   B: back");
        lcd_flush();
        input_event_t ev;
        while ((ev = get_input()) == EV_NONE) vTaskDelay(pdMS_TO_TICKS(10));
        if (ev == EV_TAP && tap_in(0, 28, SCREEN_W, ROWS * RH) && top + (tap_y - 28) / RH < country_count) { sel = top + (tap_y - 28) / RH; ev = EV_SELECT; }
        if (ev == EV_UP) { sel = (sel + country_count - 1) % country_count; snd_move(); }
        if (ev == EV_DOWN) { sel = (sel + 1) % country_count; snd_move(); }
        if (ev == EV_LEFT) sel = sel > ROWS ? sel - ROWS : 0;
        if (ev == EV_RIGHT) sel = sel + ROWS < country_count ? sel + ROWS : country_count - 1;
        if (ev == EV_STOP) { snd_back(); return now; }
        if (ev == EV_SELECT) { snd_select(); return sel; }
    }
}

void world_app(void)
{
    if (!time_valid() && !wait_for_wifi("WORLD CLOCK")) exit_to_bootmenu();
    load();
    int sel = 0;
    int64_t last = 0;
    bool big = false, dirty = true;
    while (1)
    {
        if (dirty || now_ms() - last > 500)
        {
            dirty = false;
            last = now_ms();
            gfx_clear(C_BG);
            draw_header("WORLD CLOCK", BLUE);
            if (!time_valid())
            {
                draw_spinner(SCREEN_W / 2, 110, 12, BLUE);
                gfx_text_center(SCREEN_W / 2, 136, "Getting the time...", F_NORMAL, C_MUTED);
                lcd_flush();
                continue;
            }
            const country_t *c = &countries[slot[sel]];
            struct tm t, here;
            time_at(c->tz, &t);
            time_at(country_current()->tz, &here);
            char s[48];
            if (big)
            {
                flag_draw(flag_of(slot[sel]), SCREEN_W / 2 - 10, 38);
                snprintf(s, sizeof(s), "%s, %s", c->city, c->name);
                gfx_text_center(SCREEN_W / 2, 60, s, F_BOLD, C_WHITE);
                int h = cfg.clock12 ? (t.tm_hour % 12 ? t.tm_hour % 12 : 12) : t.tm_hour, d[4] = {h / 10, h % 10, t.tm_min / 10, t.tm_min % 10};
                for (int i = 0; i < 4; i++) seg_digit(46 + i * 52 + (i > 1 ? 22 : 0), 92, 44, 78, 9, d[i], BLUE, C_CARD);
                if (t.tm_sec % 2 == 0) { gfx_circle(158, 118, 4, BLUE); gfx_circle(158, 144, 4, BLUE); }
                strftime(s, sizeof(s), cfg.clock12 ? "%p  %A %d %B" : "%A %d %B", &t);
                gfx_text_center(SCREEN_W / 2, 184, s, F_NORMAL, C_TEXT);
            }
            else
            {
                draw_map();
                int x, y;
                for (int i = 0; i < SLOTS; i++)
                {
                    spot(countries[slot[i]].lat, countries[slot[i]].lon, &x, &y);
                    gfx_circle(x, y, i == sel ? 5 : 3, HEX(0xFFFFFF));
                    gfx_circle(x, y, i == sel ? 3 : 2, HEX(0xFF4D4D));
                }
                for (int i = 0; i < SLOTS; i++)                       // the cities: 5 cards
                {
                    int cx = 3 + i * 63;
                    const country_t *q = &countries[slot[i]];
                    time_at(q->tz, &t);
                    bool hl = i == sel, day = t.tm_hour >= 7 && t.tm_hour < 20;
                    gfx_round_rect(cx, 153, 60, 68, 9, hl ? C_ACCENT : C_CARD);
                    uint16_t a = hl ? C_SEL_TEXT : C_WHITE, b = hl ? C_SEL_TEXT : C_MUTED;
                    flag_draw(flag_of(slot[i]), cx + 7, 157);
                    gfx_circle(cx + 46, 164, 5, day ? HEX(0xFFC83D) : HEX(0xC8D2F0));
                    if (!day) gfx_circle(cx + 49, 162, 4, hl ? C_ACCENT : C_CARD);
                    clock_text(s, sizeof(s), &t);
                    gfx_text_center(cx + 30, 174, s, cfg.clock12 ? F_BOLD_S : F_BOLD, a);
                    gfx_text(cx + (gfx_text_width(q->city, F_SMALL) < 56 ? 30 - gfx_text_width(q->city, F_SMALL) / 2 : 3), 193, q->city, F_SMALL, b, 56);
                    int diff = t.tm_hour * 60 + t.tm_min - here.tm_hour * 60 - here.tm_min + (t.tm_wday != here.tm_wday ? ((t.tm_wday - here.tm_wday + 7) % 7 == 1 ? 1440 : -1440) : 0);
                    if (diff % 60) snprintf(s, sizeof(s), "%+d:%02d h", diff / 60, abs(diff % 60));
                    else snprintf(s, sizeof(s), diff ? "%+d h" : "same", diff / 60);
                    gfx_text_center(cx + 30, 206, s, F_SMALL, b);
                }
            }
            draw_footer(big ? "< >: next city   D or tap: the map   B: home" : "< >: city   A: another city   D: big clock   B: home");
            lcd_flush();
        }
        input_event_t ev = get_input();
        if (ev != EV_NONE) dirty = true;
        if (ev == EV_LEFT) { sel = (sel + SLOTS - 1) % SLOTS; snd_move(); }
        if (ev == EV_RIGHT) { sel = (sel + 1) % SLOTS; snd_move(); }
        if (ev == EV_TAP && big) ev = EV_OPTION;
        else if (ev == EV_TAP && tap_y >= 150 && tap_y < 222) { int i = tap_x / 63; i = i > 4 ? 4 : i; if (i == sel) ev = EV_SELECT; sel = i; }
        if (ev == EV_OPTION) { big = !big; snd_select(); }
        if (ev == EV_SELECT) { snd_select(); slot[sel] = pick(slot[sel]); save(); }
        if (ev == EV_STOP) { if (big) big = false; else { snd_back(); exit_to_bootmenu(); } }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
