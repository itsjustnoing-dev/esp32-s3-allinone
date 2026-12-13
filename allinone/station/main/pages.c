// The three main pages. Each one has a WiFi version and a "no WiFi" version
// (then only the DHT11 works and a "click here" link leads to the WiFi screen).
#include "station.h"
#include "syscfg.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

static const char *DAYS[7] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
static const char *MONTHS[12] = {"January", "February", "March", "April", "May", "June", "July",
                                 "August", "September", "October", "November", "December"};
static bool link_on;

bool page_link_active(void) { return link_on; }

// ---------------------------------------------------------------- small helpers

static int weekday_of(const char *ymd)
{
    int y, m, d;
    if (sscanf(ymd, "%d-%d-%d", &y, &m, &d) != 3) return 0;
    struct tm tm = {.tm_year = y - 1900, .tm_mon = m - 1, .tm_mday = d, .tm_hour = 12};
    mktime(&tm);
    return tm.tm_wday;
}

static bool local_time(struct tm *out)
{
    if (!time_valid()) return false;
    time_t t = time(NULL);
    localtime_r(&t, out);
    return true;
}

static void fmt_clock(char *out, int len, const struct tm *tm)
{
    if (cfg.clock12) snprintf(out, len, "%d:%02d %s", tm->tm_hour % 12 ? tm->tm_hour % 12 : 12, tm->tm_min, tm->tm_hour < 12 ? "AM" : "PM");
    else snprintf(out, len, "%02d:%02d", tm->tm_hour, tm->tm_min);
}

static void dots(int page)
{
    for (int i = 0; i < PAGE_COUNT; i++)
    {
        int x = SCREEN_W / 2 + (i - 1) * 14;
        if (i == page) gfx_round_rect(x - 5, 233, 10, 5, 2, C_ACCENT);
        else gfx_circle(x, 235, 2, C_DIM);
    }
    // little arrows at the sides: "you can swipe"
    gfx_triangle(2, 120, 7, 113, 7, 127, C_LINE);
    gfx_triangle(SCREEN_W - 3, 120, SCREEN_W - 8, 113, SCREEN_W - 8, 127, C_LINE);
}

static void card(int x, int y, int w, int h, const char *label)
{
    gfx_round_rect(x, y, w, h, 10, C_CARD);
    if (label) gfx_text(x + 9, y + 5, label, F_SMALL, C_MUTED, w - 16);
}

// 7-segment digit, like an old alarm clock. bits: a b c d e f g
void seg_digit(int x, int y, int w, int h, int t, int digit, uint16_t on, uint16_t off)
{
    static const uint8_t SEG[11] = {0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F, 0x00};
    uint8_t s = SEG[digit < 0 || digit > 9 ? 10 : digit];
    int hh = h / 2, r = t / 2;
    struct { int x, y, w, h; } seg[7] = {
        {x + t / 2 + 1, y, w - t - 2, t},                         // a top
        {x + w - t, y + t / 2 + 1, t, hh - t / 2 - 2},            // b top right
        {x + w - t, y + hh + 1, t, hh - t / 2 - 2},               // c bottom right
        {x + t / 2 + 1, y + h - t, w - t - 2, t},                 // d bottom
        {x, y + hh + 1, t, hh - t / 2 - 2},                       // e bottom left
        {x, y + t / 2 + 1, t, hh - t / 2 - 2},                    // f top left
        {x + t / 2 + 1, y + hh - t / 2, w - t - 2, t},            // g middle
    };
    for (int i = 0; i < 7; i++)
        gfx_round_rect(seg[i].x, seg[i].y, seg[i].w, seg[i].h, r, (s >> i) & 1 ? on : off);
}

static void big_clock(int y, const struct tm *tm)
{
    const int W = 38, H = 66, T = 8, GAP = 8;
    uint16_t on = C_ACCENT, off = C_CARD2;
    int x = (SCREEN_W - (4 * W + 2 * GAP + 28)) / 2;
    int hour = -1, min = -1;
    if (tm)
    {
        hour = cfg.clock12 ? (tm->tm_hour % 12 ? tm->tm_hour % 12 : 12) : tm->tm_hour;
        min = tm->tm_min;
    }
    int d[4] = {hour < 0 ? -1 : hour / 10, hour < 0 ? -1 : hour % 10, min < 0 ? -1 : min / 10, min < 0 ? -1 : min % 10};
    if (cfg.clock12 && hour >= 0 && hour < 10) d[0] = -1;   // " 9:05" instead of "09:05"
    seg_digit(x, y, W, H, T, d[0], on, off);
    seg_digit(x + W + GAP, y, W, H, T, d[1], on, off);
    // blinking colon
    bool colon = tm && tm->tm_sec % 2 == 0;
    int cx = x + 2 * W + GAP + 14;
    gfx_circle(cx, y + H / 3, 4, colon ? on : off);
    gfx_circle(cx, y + H * 2 / 3, 4, colon ? on : off);
    seg_digit(x + 2 * W + GAP + 28, y, W, H, T, d[2], on, off);
    seg_digit(x + 3 * W + 2 * GAP + 28, y, W, H, T, d[3], on, off);
    int rx = x + 4 * W + 2 * GAP + 28 + 6;
    if (tm)
    {
        char s[8];
        snprintf(s, sizeof(s), "%02d", tm->tm_sec);
        gfx_text(rx, y + H - 16, s, F_BOLD, C_MUTED, 0);
        if (cfg.clock12) gfx_text(rx, y + 2, tm->tm_hour < 12 ? "AM" : "PM", F_BOLD_S, C_ACCENT, 0);
    }
}

// Room values from the DHT11. Returns false when there is nothing to show.
static bool room(float *t, float *h) { return dht_get(t, h); }

// One centred line that never runs off the screen (too long = starts at the left and gets "...")
static void fun_line(int y, const char *text, uint16_t c)
{
    if (gfx_text_width(text, F_SMALL) <= SCREEN_W - 16) gfx_text_center(SCREEN_W / 2, y, text, F_SMALL, c);
    else gfx_text(8, y, text, F_SMALL, c, SCREEN_W - 16);
}

// Draws text on up to max_lines lines of width w, breaking between words.
static void text_wrap(int x, int y, int w, const char *text, const font_t *f, uint16_t c, int max_lines, int line_h)
{
    char line[96];
    const char *p = text;
    for (int l = 0; l < max_lines && *p; l++)
    {
        int len = 0, last_space = -1;
        while (p[len] && len < (int)sizeof(line) - 1)
        {
            line[len] = p[len];
            line[len + 1] = 0;
            if (gfx_text_width(line, f) > w) break;
            if (p[len] == ' ') last_space = len;
            len++;
        }
        if (p[len] && last_space > 0 && l < max_lines - 1) len = last_space;
        memcpy(line, p, len);
        line[len] = 0;
        gfx_text(x, y + l * line_h, line, f, c, l == max_lines - 1 ? w : 0);
        p += len;
        while (*p == ' ') p++;
    }
}

// "Not connected to WiFi, click here to connect to WiFi" - the link is always the selected item.
void wifi_link(int y)
{
    link_on = true;
    bool busy = net_conn_state() == CONN_BUSY;
    int pulse = (int)(now_ms() / 400) % 2;
    gfx_round_rect(10, y, SCREEN_W - 20, 54, 12, pulse ? C_ACCENT : th.accent_soft);
    gfx_round_rect(12, y + 2, SCREEN_W - 24, 50, 10, C_CARD);
    if (busy)
    {
        draw_spinner(28, y + 15, 7, C_ACCENT);
        gfx_text(44, y + 7, "Connecting to the saved WiFi...", F_NORMAL, C_TEXT, SCREEN_W - 64);
    }
    else
        gfx_text_center(SCREEN_W / 2, y + 7, "Not connected to WiFi,", F_NORMAL, C_TEXT);
    const char *a = "click here", *b = " to connect to WiFi";
    int wa = gfx_text_width(a, F_BOLD), wb = gfx_text_width(b, F_NORMAL);
    int x = (SCREEN_W - wa - wb) / 2, ty = y + 29;
    gfx_round_rect(x - 5, ty - 2, wa + 10, 20, 5, C_CARD2);
    gfx_text(x, ty, a, F_BOLD, C_ACCENT, 0);
    gfx_rect(x, ty + 16, wa, 2, C_ACCENT);   // underline
    gfx_text(x + wa, ty, b, F_NORMAL, C_TEXT, 0);
}

static void dht_problem(int y)
{
    gfx_text_center(SCREEN_W / 2, y, dht_missing() ? "DHT11 not found" : "Reading the DHT11...", F_BOLD, C_ORANGE);
    if (dht_missing()) gfx_text_center(SCREEN_W / 2, y + 22, "Check the data wire on " TXT_DHT_PIN, F_SMALL, C_MUTED);
    else draw_spinner(SCREEN_W / 2, y + 32, 8, C_ORANGE);
}

static void weather_waiting(int cx, int y, const char *what)
{
    if (weather_failed() && !weather_busy())
    {
        gfx_text_center(cx, y, "The clouds aren't answering", F_BOLD, C_ORANGE);
        gfx_text_center(cx, y + 22, "Press MODE to try again", F_SMALL, C_MUTED);
    }
    else
    {
        draw_spinner(cx, y + 6, 9, C_ACCENT);
        gfx_text_center(cx, y + 24, what, F_SMALL, C_MUTED);
    }
}

// ---------------------------------------------------------------- page 1: clock + weather now

static void page_now(void)
{
    draw_header("WEATHER STATION", C_ACCENT);
    struct tm tm;
    weather_t w;
    weather_get(&w);
    float rt, rh;
    if (!net_connected())
    {
        // no WiFi: just the room
        draw_thermo(20, 34, C_TEXT, C_BG);
        gfx_text(38, 36, "ROOM  (DHT11)", F_BOLD_S, C_MUTED, 0);
        if (room(&rt, &rh))
        {
            char t[16], h[24];
            fmt_temp(t, sizeof(t), rt, false, true);
            int tw = gfx_text_width(t, F_BOLD) * 3;
            gfx_text_big((SCREEN_W - tw) / 2 - 8, 52, t, F_BOLD, C_WHITE, 3);
            gfx_text((SCREEN_W + tw) / 2 - 4, 56, cfg.fahrenheit ? "F" : "C", F_BOLD, C_MUTED, 0);
            snprintf(h, sizeof(h), "Humidity %d%%", (int)(rh + 0.5f));
            int hw = gfx_text_width(h, F_BOLD);
            draw_drop((SCREEN_W - hw) / 2 - 12, 112, 5, C_BLUE);
            gfx_text((SCREEN_W - hw) / 2, 104, h, F_BOLD, C_BLUE, 0);
            fun_line(128, fun_room(rt, rh, FUN_SLOT()), C_YELLOW);
        }
        else
            dht_problem(70);
        wifi_link(160);
        fun_line(217, fun_offline(FUN_SLOT()), C_DIM);
        dots(0);
        return;
    }

    bool have_time = local_time(&tm);
    big_clock(32, have_time ? &tm : NULL);
    char line[64];
    if (have_time) snprintf(line, sizeof(line), "%s %d %s", DAYS[tm.tm_wday], tm.tm_mday, MONTHS[tm.tm_mon]);
    else strcpy(line, "Getting the time...");
    gfx_text_center(SCREEN_W / 2, 104, line, F_NORMAL, C_TEXT);
    gfx_rect(16, 127, SCREEN_W - 32, 1, C_LINE);

    if (!w.valid) { weather_waiting(SCREEN_W / 2, 150, "Getting the weather..."); dots(0); return; }
    draw_weather_icon(w.code, w.is_day, 52, 174, 38, C_BG);
    char t[16];
    fmt_temp(t, sizeof(t), w.temp, true, false);
    gfx_text_big(100, 134, t, F_BOLD, C_WHITE, 2);
    gfx_text(100, 168, weather_text(w.code), F_NORMAL, C_TEXT, 136);
    snprintf(line, sizeof(line), "%s, %s", country_current()->city, country_current()->name);
    gfx_text(100, 188, line, F_SMALL, C_MUTED, 136);
    // today: high / low / rain, on the right
    char hi[12], lo[12];
    fmt_temp(hi, sizeof(hi), w.tmax[0], false, false);
    fmt_temp(lo, sizeof(lo), w.tmin[0], false, false);
    gfx_round_rect(240, 134, 72, 77, 10, C_CARD);
    gfx_text(248, 140, "High", F_SMALL, C_MUTED, 0);
    gfx_text(282, 139, hi, F_BOLD_S, C_ORANGE, 0);
    gfx_text(248, 160, "Low", F_SMALL, C_MUTED, 0);
    gfx_text(282, 159, lo, F_BOLD_S, C_BLUE, 0);
    if (room(&rt, &rh))
    {
        char r[12];
        fmt_temp(r, sizeof(r), rt, false, false);
        gfx_text(248, 180, "Room", F_SMALL, C_MUTED, 0);
        gfx_text(282, 179, r, F_BOLD_S, C_GREEN, 0);
    }
    if (w.rain[0] >= 0)
    {
        snprintf(line, sizeof(line), "%d%%", w.rain[0]);
        draw_drop(254, 204, 4, C_BLUE);
        gfx_text(264, 196, line, F_BOLD_S, C_BLUE, 0);
    }
    fun_line(216, fun_weather(w.code, w.temp, w.is_day, FUN_SLOT()), C_YELLOW);
    dots(0);
}

// ---------------------------------------------------------------- page 2: everything at once

static void page_all(void)
{
    draw_header("OVERVIEW", C_BLUE);
    weather_t w;
    weather_get(&w);
    float rt = 0, rh = 0;
    bool have_room = room(&rt, &rh);
    char a[32], b[48];

    if (!net_connected())
    {
        card(6, 30, 151, 92, "ROOM TEMPERATURE");
        card(163, 30, 151, 92, "ROOM HUMIDITY");
        if (have_room)
        {
            fmt_temp(a, sizeof(a), rt, true, true);
            gfx_text_big(16, 56, a, F_BOLD, C_WHITE, 2);
            snprintf(a, sizeof(a), "%d%%", (int)(rh + 0.5f));
            gfx_text_big(173, 56, a, F_BOLD, C_BLUE, 2);
            // humidity bar
            gfx_round_rect(173, 100, 130, 6, 3, C_LINE);
            gfx_round_rect(173, 100, 130 * (rh > 100 ? 100 : (int)rh) / 100 + 1, 6, 3, C_BLUE);
            fun_line(130, fun_room(rt, rh, FUN_SLOT()), C_YELLOW);
        }
        else
            dht_problem(56);
        wifi_link(160);
        fun_line(217, fun_offline(FUN_SLOT() + 2), C_DIM);
        dots(1);
        return;
    }

    // time
    struct tm tm;
    card(6, 30, 151, 90, "TIME");
    if (local_time(&tm))
    {
        fmt_clock(a, sizeof(a), &tm);
        gfx_text_big(16, 50, a, F_BOLD, C_WHITE, cfg.clock12 ? 1 : 2);
        snprintf(b, sizeof(b), "%s %d %.3s", DAYS[tm.tm_wday], tm.tm_mday, MONTHS[tm.tm_mon]);
        gfx_text(15, 96, b, F_SMALL, C_MUTED, 136);
    }
    else
        gfx_text(15, 56, "--:--", F_BOLD, C_DIM, 0);

    // outside
    card(163, 30, 151, 90, "OUTSIDE");
    if (w.valid)
    {
        draw_weather_icon(w.code, w.is_day, 284, 62, 20, C_CARD);
        fmt_temp(a, sizeof(a), w.temp, true, false);
        gfx_text_big(172, 50, a, F_BOLD, C_WHITE, 2);
        fmt_temp(a, sizeof(a), w.feels, false, false);
        snprintf(b, sizeof(b), "Feels like %s", a);
        gfx_text(172, 96, b, F_SMALL, C_MUTED, 136);
    }
    else
        weather_waiting(238, 60, "Loading...");

    // room (DHT11)
    card(6, 126, 151, 90, "ROOM  (DHT11)");
    if (have_room)
    {
        draw_thermo(136, 150, C_TEXT, C_CARD);
        fmt_temp(a, sizeof(a), rt, true, true);
        gfx_text_big(16, 146, a, F_BOLD, C_GREEN, 2);
        snprintf(b, sizeof(b), "Humidity %d%%", (int)(rh + 0.5f));
        gfx_text(15, 192, b, F_SMALL, C_BLUE, 0);
    }
    else
    {
        gfx_text(15, 150, dht_missing() ? "Not found" : "Reading...", F_BOLD, C_ORANGE, 0);
        if (dht_missing()) gfx_text(15, 172, "Check " TXT_DHT_PIN, F_SMALL, C_MUTED, 0);
    }

    // weather details
    card(163, 126, 151, 90, "WEATHER");
    if (w.valid)
    {
        gfx_text(172, 144, weather_text(w.code), F_BOLD_S, C_WHITE, 136);
        snprintf(b, sizeof(b), "Humidity %d%%", w.hum);
        gfx_text(172, 162, b, F_SMALL, C_TEXT, 0);
        if (cfg.fahrenheit) snprintf(b, sizeof(b), "Wind %d mph", (int)(w.wind * 0.621f + 0.5f));
        else snprintf(b, sizeof(b), "Wind %d km/h", (int)(w.wind + 0.5f));
        gfx_text(172, 178, b, F_SMALL, C_TEXT, 0);
        gfx_text(172, 196, country_current()->city, F_SMALL, C_MUTED, 136);
    }

    // inside vs outside
    if (have_room && FUN_SLOT() % 2)
        fun_line(218, fun_room(rt, rh, FUN_SLOT() / 2), C_YELLOW);
    else if (have_room && w.valid)
    {
        int diff = (int)(rt - w.temp + (rt > w.temp ? 0.5f : -0.5f));
        if (cfg.fahrenheit) diff = diff * 9 / 5;
        if (diff > 0) snprintf(b, sizeof(b), "Inside is %d° warmer than outside", diff);
        else if (diff < 0) snprintf(b, sizeof(b), "Inside is %d° colder than outside", -diff);
        else strcpy(b, "Inside and outside are the same");
        gfx_text_center(SCREEN_W / 2, 218, b, F_SMALL, C_ACCENT);
    }
    dots(1);
}

// ---------------------------------------------------------------- page 3: today + the next days

static void page_forecast(void)
{
    draw_header("FORECAST", C_ORANGE);
    weather_t w;
    weather_get(&w);
    if (!net_connected())
    {
        gfx_text_center(SCREEN_W / 2, 50, "The forecast needs WiFi", F_BOLD, C_WHITE);
        gfx_text_center(SCREEN_W / 2, 74, "Connect once, and the ESP remembers it", F_SMALL, C_MUTED);
        draw_weather_icon(2, true, SCREEN_W / 2, 118, 26, C_BG);
        wifi_link(160);
        fun_line(217, fun_offline(FUN_SLOT() + 4), C_DIM);
        dots(2);
        return;
    }
    struct tm tm;
    char line[64];
    if (local_time(&tm))
    {
        snprintf(line, sizeof(line), "Today is %s", DAYS[tm.tm_wday]);
        gfx_text(10, 30, line, F_BOLD, C_WHITE, 0);
        snprintf(line, sizeof(line), "%d %s %d", tm.tm_mday, MONTHS[tm.tm_mon], tm.tm_year + 1900);
        gfx_text(10, 50, line, F_SMALL, C_MUTED, 0);
    }
    else if (w.valid)
    {
        snprintf(line, sizeof(line), "Today is %s", DAYS[weekday_of(w.date[0])]);
        gfx_text(10, 30, line, F_BOLD, C_WHITE, 0);
    }
    if (!w.valid || w.days < 2) { weather_waiting(SCREEN_W / 2, 110, "Getting the forecast..."); dots(2); return; }

    // today, small, at the top right
    char hi[12], lo[12];
    fmt_temp(hi, sizeof(hi), w.tmax[0], false, false);
    fmt_temp(lo, sizeof(lo), w.tmin[0], false, false);
    snprintf(line, sizeof(line), "%s / %s", hi, lo);
    draw_weather_icon(w.dcode[0], true, 230, 44, 13, C_BG);
    gfx_text(250, 32, "Today", F_SMALL, C_MUTED, 0);
    gfx_text(250, 47, line, F_BOLD_S, C_TEXT, 0);

    // tomorrow, big
    gfx_round_rect(6, 66, 308, 88, 12, C_CARD);
    draw_weather_icon(w.dcode[1], true, 44, 104, 28, C_CARD);
    snprintf(line, sizeof(line), "Tomorrow - %s", DAYS[weekday_of(w.date[1])]);
    gfx_text(86, 73, line, F_BOLD_S, C_ORANGE, 0);
    gfx_text(86, 89, weather_text(w.dcode[1]), F_BOLD, C_WHITE, 222);
    fmt_temp(hi, sizeof(hi), w.tmax[1], false, false);
    fmt_temp(lo, sizeof(lo), w.tmin[1], false, false);
    if (w.rain[1] >= 0) snprintf(line, sizeof(line), "High %s   Low %s   Rain %d%%", hi, lo, w.rain[1]);
    else snprintf(line, sizeof(line), "High %s   Low %s", hi, lo);
    gfx_text(86, 108, line, F_SMALL, C_TEXT, 222);
    const char *tip = FUN_SLOT() % 2 ? fun_weather(w.dcode[1], w.tmax[1], true, FUN_SLOT() / 2)
                                     : weather_tip(w.dcode[1], w.tmax[1], w.tmin[1], w.rain[1]);
    text_wrap(86, 124, 222, tip, F_SMALL, C_YELLOW, 2, 13);

    // the days after
    int n = w.days - 2 < 4 ? w.days - 2 : 4;
    for (int i = 0; i < n; i++)
    {
        int d = i + 2, x = 6 + i * 77;
        gfx_round_rect(x, 158, 74, 70, 10, C_CARD);
        char day[4];
        snprintf(day, sizeof(day), "%.3s", DAYS[weekday_of(w.date[d])]);
        gfx_text_center(x + 37, 160, day, F_BOLD_S, C_ORANGE);
        draw_weather_icon(w.dcode[d], true, x + 37, 189, 13, C_CARD);
        fmt_temp(hi, sizeof(hi), w.tmax[d], false, false);
        fmt_temp(lo, sizeof(lo), w.tmin[d], false, false);
        int wh = gfx_text_width(hi, F_BOLD_S), wl = gfx_text_width(lo, F_SMALL);
        int tx = x + 37 - (wh + 6 + wl) / 2;
        gfx_text(tx, 211, hi, F_BOLD_S, C_WHITE, 0);
        gfx_text(tx + wh + 6, 212, lo, F_SMALL, C_MUTED, 0);
    }
    dots(2);
}

void draw_page(int page)
{
    link_on = false;
    gfx_clear(C_BG);
    if (page == 0) page_now();
    else if (page == 1) page_all();
    else page_forecast();
}
