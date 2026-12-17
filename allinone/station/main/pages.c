// The five pages: now, the next hours, the week, wind + air, sun + moon. Everything comes over WiFi (Open-Meteo),
// so without WiFi there is one page that leads to the WiFi list.
#include "station.h"
#include "syscfg.h"
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <math.h>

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


static void dots(int page)
{
    for (int i = 0; i < PAGE_COUNT; i++)
    {
        int x = SCREEN_W / 2 + (i * 2 - (PAGE_COUNT - 1)) * 7;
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

static void weather_waiting(int cx, int y, const char *what)
{
    if (weather_failed() && !weather_busy())
    {
        gfx_text_center(cx, y, "The clouds aren't answering", F_BOLD, C_ORANGE);
        gfx_text_center(cx, y + 22, "Press D to try again", F_SMALL, C_MUTED);
    }
    else
    {
        draw_spinner(cx, y + 6, 9, C_ACCENT);
        gfx_text_center(cx, y + 24, what, F_SMALL, C_MUTED);
    }
}

static const char *place(void) { return cfg.town[0] ? cfg.town : country_current()->city; }

static void hhmm(char *out, int len, int min)
{
    if (min < 0) { snprintf(out, len, "--"); return; }
    if (cfg.clock12) snprintf(out, len, "%d:%02d %s", min / 60 % 12 ? min / 60 % 12 : 12, min % 60, min < 720 ? "am" : "pm");
    else snprintf(out, len, "%02d:%02d", min / 60, min % 60);
}

static uint16_t temp_color(float c)
{
    return c < 0 ? HEX(0x7FB2FF) : c < 10 ? HEX(0x5FD0F0) : c < 18 ? HEX(0x55DB9A) : c < 25 ? HEX(0xFFD45A) : c < 32 ? HEX(0xFFA040) : HEX(0xFF6868);
}

// no WiFi: the same page everywhere
static bool offline(int page)
{
    if (net_connected()) return false;
    struct tm tm;
    draw_header("WEATHER", C_ACCENT);
    big_clock(34, local_time(&tm) ? &tm : NULL);
    gfx_text_center(SCREEN_W / 2, 112, "The weather comes over WiFi", F_BOLD, C_WHITE);
    gfx_text_center(SCREEN_W / 2, 134, "Connect once, then it goes by itself", F_SMALL, C_MUTED);
    wifi_link(158);
    fun_line(216, fun_offline(FUN_SLOT() + page), C_DIM);
    dots(page);
    return true;
}

// ---------------------------------------------------------------- page 1: clock + weather now

static void page_now(const weather_t *w)
{
    struct tm tm;
    char line[80], t[16];
    draw_header("WEATHER STATION", C_ACCENT);
    bool have_time = local_time(&tm);
    big_clock(30, have_time ? &tm : NULL);
    if (have_time) snprintf(line, sizeof(line), "%s %d %s", DAYS[tm.tm_wday], tm.tm_mday, MONTHS[tm.tm_mon]);
    else strcpy(line, "Getting the time...");
    gfx_text_center(SCREEN_W / 2, 101, line, F_NORMAL, C_TEXT);
    gfx_rect(16, 122, SCREEN_W - 32, 1, C_LINE);
    if (!w->valid) { weather_waiting(SCREEN_W / 2, 150, "Getting the weather..."); dots(0); return; }
    draw_weather_icon(w->code, w->is_day, 50, 168, 38, C_BG);
    fmt_temp(t, sizeof(t), w->temp, true, false);
    gfx_text_big(98, 128, t, F_BOLD, C_WHITE, 2);
    gfx_text(98, 162, weather_text(w->code), F_NORMAL, C_TEXT, 128);
    fmt_temp(t, sizeof(t), w->feels, false, false);
    snprintf(line, sizeof(line), "Feels like %s", t);
    gfx_text(98, 181, line, F_SMALL, C_MUTED, 128);
    gfx_text(98, 196, place(), F_SMALL, C_ACCENT, 128);
    // today: high / low / rain / sun, on the right
    gfx_round_rect(230, 128, 82, 84, 10, C_CARD);
    const char *lab[4] = {"High", "Low", "Rain", "Wind"};
    uint16_t col[4] = {C_ORANGE, C_BLUE, C_BLUE, C_GREEN};
    for (int i = 0; i < 4; i++)
    {
        if (i == 0) fmt_temp(t, sizeof(t), w->tmax[0], false, false);
        else if (i == 1) fmt_temp(t, sizeof(t), w->tmin[0], false, false);
        else if (i == 2) snprintf(t, sizeof(t), w->rain[0] >= 0 ? "%d%%" : "--", w->rain[0]);
        else snprintf(t, sizeof(t), "%d", (int)(cfg.fahrenheit ? w->wind * 0.621f + 0.5f : w->wind + 0.5f));
        gfx_text(239, 133 + i * 19, lab[i], F_SMALL, C_MUTED, 0);
        gfx_text(304 - gfx_text_width(t, F_BOLD_S), 133 + i * 19, t, F_BOLD_S, col[i], 0);
    }
    fun_line(215, fun_weather(w->code, w->temp, w->is_day, FUN_SLOT()), C_YELLOW);
    dots(0);
}

// ---------------------------------------------------------------- page 2: the next 24 hours

static void page_hours(const weather_t *w)
{
    draw_header("NEXT 24 HOURS", C_BLUE);
    if (!w->valid || w->hours < 6) { weather_waiting(SCREEN_W / 2, 110, "Counting the hours..."); dots(1); return; }
    int n = w->hours;
    float lo = 99, hi = -99;
    for (int i = 0; i < n; i++) { if (w->htemp[i] < lo) lo = w->htemp[i]; if (w->htemp[i] > hi) hi = w->htemp[i]; }
    if (hi - lo < 4) { float m = (hi + lo) / 2; hi = m + 2; lo = m - 2; }
    char t[16];
    card(6, 28, 308, 118, NULL);
    gfx_text(15, 33, "Temperature", F_SMALL, C_MUTED, 0);
    const float X0 = 22, DX = 276.0f / (n - 1);
    float px = 0, py = 0;
    for (int i = 0; i < n; i++)
    {
        float x = X0 + i * DX, y = 122 - (w->htemp[i] - lo) / (hi - lo) * 46;
        if (i) gfx_line(px, py, x, y, 3, temp_color((w->htemp[i] + w->htemp[i - 1]) / 2));
        px = x; py = y;
    }
    for (int i = 0; i < n; i += 4)                 // a number and an icon every 4 hours
    {
        float x = X0 + i * DX, y = 122 - (w->htemp[i] - lo) / (hi - lo) * 46;
        fmt_temp(t, sizeof(t), w->htemp[i], false, false);
        gfx_circle((int)x, (int)y, 4, C_CARD);
        gfx_circle((int)x, (int)y, 3, C_WHITE);
        int tx = (int)x;
        tx = tx < 24 ? 24 : tx > 296 ? 296 : tx;
        gfx_text_center(tx, (int)y - 19, t, F_BOLD_S, C_WHITE);
        int h = (w->h0 + i) % 24;
        snprintf(t, sizeof(t), i ? "%02dh" : "now", h);
        gfx_text_center(tx, 129, t, F_SMALL, C_MUTED);
    }
    for (int i = 2; i < n; i += 4) draw_weather_icon(w->hcode[i], w->hday[i], (int)(X0 + i * DX), 161, 11, C_BG);
    // the chance of rain: blue bars
    card(6, 174, 308, 54, NULL);
    gfx_text(15, 177, "Chance of rain", F_SMALL, C_MUTED, 0);
    int best = 0;
    for (int i = 0; i < n; i++)
    {
        int v = w->hrain[i] * 30 / 100, x = (int)(X0 + i * DX) - 4;
        if (w->hrain[i] > w->hrain[best]) best = i;
        gfx_round_rect(x, 224 - (v < 2 ? 2 : v), 8, v < 2 ? 2 : v, 2, v < 2 ? C_LINE : C_BLUE);
    }
    if (w->hrain[best] < 15) strcpy(t, "dry!");
    else snprintf(t, sizeof(t), "%d%% at %02dh", w->hrain[best], (w->h0 + best) % 24);
    gfx_text(304 - gfx_text_width(t, F_BOLD_S), 177, t, F_BOLD_S, w->hrain[best] < 15 ? C_GREEN : C_BLUE, 0);
    dots(1);
}

// ---------------------------------------------------------------- page 3: the week

static void page_week(const weather_t *w)
{
    draw_header("THE WEEK", C_ORANGE);
    if (!w->valid || w->days < 2) { weather_waiting(SCREEN_W / 2, 110, "Getting the forecast..."); dots(2); return; }
    float lo = 99, hi = -99;
    for (int i = 0; i < w->days; i++) { if (w->tmin[i] < lo) lo = w->tmin[i]; if (w->tmax[i] > hi) hi = w->tmax[i]; }
    if (hi - lo < 1) hi = lo + 1;
    char t[16];
    for (int i = 0; i < w->days; i++)
    {
        int y = 27 + i * 29;
        gfx_round_rect(6, y, 308, 27, 8, i ? C_CARD : C_CARD2);
        snprintf(t, sizeof(t), "%s", i == 0 ? "Today" : i == 1 ? "Tomorrow" : DAYS[weekday_of(w->date[i])]);
        gfx_text(14, y + 6, t, F_BOLD_S, i ? C_TEXT : C_WHITE, 76);
        draw_weather_icon(w->dcode[i], true, 106, y + 13, 11, i ? C_CARD : C_CARD2);
        if (w->rain[i] >= 0)
        {
            snprintf(t, sizeof(t), "%d%%", w->rain[i]);
            gfx_text(150 - gfx_text_width(t, F_SMALL) / 2, y + 7, t, F_SMALL, w->rain[i] >= 40 ? C_BLUE : C_DIM, 0);
        }
        fmt_temp(t, sizeof(t), w->tmin[i], false, false);
        gfx_text(202 - gfx_text_width(t, F_BOLD_S), y + 6, t, F_BOLD_S, C_BLUE, 0);
        // from the coldest to the warmest moment of the day, on the scale of the whole week
        int x0 = 208 + (int)((w->tmin[i] - lo) * 68 / (hi - lo)), x1 = 208 + (int)((w->tmax[i] - lo) * 68 / (hi - lo));
        gfx_round_rect(208, y + 11, 70, 5, 2, C_LINE);
        for (int x = x0; x <= x1 + 1; x++) gfx_rect(x, y + 11, 1, 5, temp_color(lo + (x - 208) * (hi - lo) / 68));
        fmt_temp(t, sizeof(t), w->tmax[i], false, false);
        gfx_text(284, y + 6, t, F_BOLD_S, C_ORANGE, 0);
    }
    dots(2);
}

// ---------------------------------------------------------------- page 4: wind, air and more numbers

static void page_air(const weather_t *w)
{
    draw_header("WIND + AIR", C_GREEN);
    if (!w->valid) { weather_waiting(SCREEN_W / 2, 110, "Asking the wind..."); dots(3); return; }
    char t[40];
    // the compass: the arrow flies where the wind goes
    card(6, 28, 150, 132, "Wind");
    int cx = 81, cy = 100;
    gfx_arc(cx, cy, 46, 3, 0, 359, C_LINE);
    static const char *const NESW[4] = {"N", "E", "S", "W"};
    for (int i = 0; i < 4; i++) gfx_text_center(cx + (i == 1 ? 55 : i == 3 ? -55 : 0), cy - 6 + (i == 0 ? -34 : i == 2 ? 34 : 0), NESW[i], F_SMALL, C_MUTED);
    float a = (w->wind_dir + 180) * 3.14159f / 180, s = sinf(a), c = cosf(a);
    gfx_line(cx - s * 20, cy + c * 20, cx + s * 20, cy - c * 20, 4, C_GREEN);
    gfx_triangle(cx + s * 30, cy - c * 30, cx + s * 14 + c * 9, cy - c * 14 + s * 9, cx + s * 14 - c * 9, cy - c * 14 - s * 9, C_GREEN);
    static const char *const DIR[8] = {"north", "north-east", "east", "south-east", "south", "south-west", "west", "north-west"};
    const char *u = cfg.fahrenheit ? "mph" : "km/h";
    float k = cfg.fahrenheit ? 0.621f : 1;
    card(162, 28, 152, 132, NULL);
    snprintf(t, sizeof(t), "%d", (int)(w->wind * k + 0.5f));
    gfx_text_big(172, 34, t, F_BOLD, C_WHITE, 2);
    gfx_text(176 + gfx_text_width(t, F_BOLD) * 2, 50, u, F_BOLD_S, C_MUTED, 0);
    snprintf(t, sizeof(t), "from the %s", DIR[(w->wind_dir + 22) / 45 % 8]);
    gfx_text(172, 70, t, F_SMALL, C_TEXT, 138);
    snprintf(t, sizeof(t), "gusts up to %d %s", (int)(w->gusts * k + 0.5f), u);
    gfx_text(172, 86, t, F_SMALL, C_TEXT, 138);
    static const char *const FORCE[8] = {"no wind at all", "a soft breeze", "leaves move", "flags wave", "good for a kite", "hold your hat!", "a storm!", "stay inside!"};
    float v = w->wind;
    text_wrap(172, 108, 136, FORCE[v < 4 ? 0 : v < 12 ? 1 : v < 20 ? 2 : v < 29 ? 3 : v < 39 ? 4 : v < 62 ? 5 : v < 89 ? 6 : 7], F_BOLD_S, C_YELLOW, 2, 16);
    // four small ones
    const char *lab[4] = {"Humidity", "Pressure", "Clouds", "Air quality"};
    for (int i = 0; i < 4; i++)
    {
        int x = 6 + i * 78;
        uint16_t col = C_WHITE;
        card(x, 166, 74, 60, NULL);
        gfx_text_center(x + 37, 170, lab[i], F_SMALL, C_MUTED);
        const char *sub = "";
        if (i == 0) { snprintf(t, sizeof(t), "%d%%", w->hum); sub = w->hum < 35 ? "dry" : w->hum < 65 ? "nice" : w->hum < 85 ? "damp" : "wet"; col = C_BLUE; }
        if (i == 1) { snprintf(t, sizeof(t), "%d", (int)(w->pressure + 0.5f)); sub = "hPa"; }
        if (i == 2) { snprintf(t, sizeof(t), "%d%%", w->cloud); sub = w->cloud < 20 ? "blue sky" : w->cloud < 70 ? "some" : "grey"; }
        if (i == 3)
        {
            if (w->aqi < 0) strcpy(t, "--");
            else snprintf(t, sizeof(t), "%d", w->aqi);
            sub = w->aqi < 0 ? "" : w->aqi <= 20 ? "very clean" : w->aqi <= 40 ? "good" : w->aqi <= 60 ? "so-so" : w->aqi <= 80 ? "bad" : "very bad";
            col = w->aqi < 0 ? C_DIM : w->aqi <= 40 ? C_GREEN : w->aqi <= 60 ? C_YELLOW : w->aqi <= 80 ? C_ORANGE : C_RED;
        }
        gfx_text_center(x + 37, 187, t, F_BOLD, col);
        gfx_text_center(x + 37, 208, sub, F_SMALL, C_TEXT);
    }
    dots(3);
}

// ---------------------------------------------------------------- page 5: sun and moon

static void page_sun(const weather_t *w)
{
    draw_header("SUN + MOON", C_YELLOW);
    struct tm tm;
    if (!w->valid || !local_time(&tm)) { weather_waiting(SCREEN_W / 2, 110, "Looking for the sun..."); dots(4); return; }
    char t[40], b[16];
    int up = w->sunrise[0], dn = w->sunset[0], now = tm.tm_hour * 60 + tm.tm_min;
    // the path of the sun over the day
    card(6, 28, 308, 112, NULL);
    const int CX = 160, BASE = 112;
    const float RX = 112, RY = 68;
    for (int i = 0; i < 60; i++)
    {
        float a0 = i * 3.14159f / 60, a1 = (i + 1) * 3.14159f / 60;
        bool past = up >= 0 && now > up && i < 60 * (now - up) / (dn - up > 0 ? dn - up : 1);
        if (!past && i % 3 == 2) continue;
        gfx_line(CX - cosf(a0) * RX, BASE - sinf(a0) * RY, CX - cosf(a1) * RX, BASE - sinf(a1) * RY, past ? 3 : 2, past ? C_YELLOW : C_LINE);
    }
    gfx_rect(20, BASE, 280, 1, C_DIM);
    if (up >= 0 && now >= up && now <= dn)
    {
        float a = 3.14159f * (now - up) / (dn - up);
        int x = CX - cosf(a) * RX, y = BASE - sinf(a) * RY;
        gfx_circle(x, y, 11, HEX(0x8A6A20));
        gfx_circle(x, y, 8, C_YELLOW);
    }
    hhmm(b, sizeof(b), up);
    gfx_text(16, 118, b, F_BOLD_S, C_ORANGE, 0);
    hhmm(b, sizeof(b), dn);
    gfx_text(304 - gfx_text_width(b, F_BOLD_S), 118, b, F_BOLD_S, C_ORANGE, 0);
    if (up >= 0)
    {
        int l = dn - up;
        snprintf(t, sizeof(t), "%d h %02d min of daylight", l / 60, l % 60);
        gfx_text_center(CX, 119, t, F_SMALL, C_TEXT);
        if (now < up) snprintf(t, sizeof(t), "Sunrise in %d h %02d", (up - now) / 60, (up - now) % 60);
        else if (now < dn) snprintf(t, sizeof(t), "Sunset in %d h %02d", (dn - now) / 60, (dn - now) % 60);
        else strcpy(t, "The sun is asleep");
        gfx_text_center(CX, 82, t, F_BOLD_S, C_WHITE);
    }
    // the moon tonight: how many days since a new moon we know (6 January 2000, 18:14 UTC)
    card(6, 146, 151, 82, NULL);
    double age = fmod(((double)time(NULL) - 947182440.0) / 86400.0, 29.530588);
    int mx = 44, my = 187, R = 24;
    float ph = age / 29.530588f;                     // 0 new, 0.5 full
    for (int y = -R; y <= R; y++)
    {
        float half = sqrtf(R * R - y * y), edge = cosf(ph * 6.28318f) * half;
        float l = ph < 0.5f ? edge : -half, r = ph < 0.5f ? half : -edge;   // the lit part (seen from the north half of the Earth)
        gfx_rect(mx - (int)half, my + y, 2 * (int)half + 1, 1, HEX(0x2A3142));
        if (r - l > 0.6f) gfx_rect(mx + (int)l, my + y, (int)(r - l + 0.5f), 1, HEX(0xF2EAD0));
    }
    static const char *const PH[8] = {"New moon", "Growing moon", "Half moon", "Almost full", "Full moon!", "Shrinking", "Half moon", "Thin moon"};
    text_wrap(78, 160, 76, PH[(int)(ph * 8 + 0.5f) % 8], F_BOLD_S, C_WHITE, 2, 16);
    int full = (int)(fmod(14.765 - age + 29.530588, 29.530588) + 0.5);
    if (full == 0 || full >= 29) strcpy(t, "it's full now"); else snprintf(t, sizeof(t), "full in %d d", full);
    gfx_text(78, 200, t, F_SMALL, C_MUTED, 76);
    // the strength of the sun
    card(163, 146, 151, 82, "Sun strength (UV)");
    float uv = w->uv[0];
    uint16_t uc = uv < 3 ? C_GREEN : uv < 6 ? C_YELLOW : uv < 8 ? C_ORANGE : C_RED;
    snprintf(t, sizeof(t), "%.0f", uv);
    gfx_text_big(174, 166, t, F_BOLD, uc, 2);
    gfx_round_rect(212, 178, 92, 7, 3, C_LINE);
    gfx_round_rect(212, 178, 7 + (int)(85 * (uv > 11 ? 11 : uv) / 11), 7, 3, uc);
    gfx_text(174, 208, uv < 3 ? "No sun cream needed" : uv < 6 ? "A cap is a good idea" : uv < 8 ? "Sun cream time!" : "Stay in the shade", F_SMALL, C_TEXT, 136);
    dots(4);
}

void draw_page(int page)
{
    link_on = false;
    gfx_clear(C_BG);
    if (offline(page)) return;
    weather_t w;
    weather_get(&w);
    if (page == 0) page_now(&w);
    else if (page == 1) page_hours(&w);
    else if (page == 2) page_week(&w);
    else if (page == 3) page_air(&w);
    else page_sun(&w);
}
