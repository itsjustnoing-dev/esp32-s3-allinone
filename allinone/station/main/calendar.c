// Calendar: a month to look at, birthdays (every year), events, school things and parties.
// Holidays are already in. The Boot Manager shows "Today: ..." for the things on today.
// Joystick = move the day, click = that day (add / delete), START = what's coming, SELECT = back to today,
// B = Boot Manager. Without WiFi the date is unknown: pick a day and choose "This is today".
#include "station.h"
#include "sfx.h"
#include "calevents.h"
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <sys/time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static EXT_RAM_BSS_ATTR cal_event_t ev[CAL_MAX];
static int nev;
static int ty, tm_, td;          // today
static bool today_known;
static int sy, sm, sd;           // the chosen day
static int64_t toast_redraw;     // keep drawing until the little message is gone
static void say(const char *m) { toast(m); toast_redraw = now_ms() + 2000; }

static const char *const MONTHS[12] = {"January", "February", "March", "April", "May", "June", "July",
                                       "August", "September", "October", "November", "December"};
static const char *const WD[7] = {"Mo", "Tu", "We", "Th", "Fr", "Sa", "Su"};
static const char *const WDL[7] = {"Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday"};
static const uint16_t KIND_COL[CAL_KINDS] = {C_RED, C_BLUE, C_ORANGE, C_PURPLE};
#define C_HOLI C_GREEN

// ---------------------------------------------------------------- dates

static bool leap(int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }
static int mdays(int y, int m) { static const int d[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31}; return m == 2 && leap(y) ? 29 : d[m - 1]; }
// 0 = Monday ... 6 = Sunday
static int weekday(int y, int m, int d)
{
    static const int t[12] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (m < 3) y--;
    int w = (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7;   // 0 = Sunday
    return (w + 6) % 7;
}
static long day_num(int y, int m, int d)   // days since a fixed day (to count "in N days")
{
    long n = d;
    for (int i = 1; i < m; i++) n += mdays(y, i);
    y--;
    return n + y * 365L + y / 4 - y / 100 + y / 400;
}
static void add_days(int *y, int *m, int *d, int n)
{
    while (n > 0) { if (++*d > mdays(*y, *m)) { *d = 1; if (++*m > 12) { *m = 1; ++*y; } } n--; }
    while (n < 0) { if (--*d < 1) { if (--*m < 1) { *m = 12; --*y; } *d = mdays(*y, *m); } n++; }
}
static void easter(int y, int *m, int *d)
{
    int a = y % 19, b = y / 100, c = y % 100, dd = b / 4, e = b % 4, f = (b + 8) / 25, g = (b - f + 1) / 3;
    int h = (19 * a + b - dd - g + 15) % 30, i = c / 4, k = c % 4, l = (32 + 2 * e + 2 * i - h - k) % 7;
    int mm = (a + 11 * h + 22 * l) / 451;
    *m = (h + l - 7 * mm + 114) / 31;
    *d = (h + l - 7 * mm + 114) % 31 + 1;
}
// the n-th Sunday of a month
static int nth_sunday(int y, int m, int n) { int first = 1 + (6 - weekday(y, m, 1) + 7) % 7; return first + (n - 1) * 7; }

// a holiday on that day? (NULL = none)
static const char *holiday(int y, int m, int d)
{
    bool be = strstr(cfg.country, "Belgi") != NULL || strstr(cfg.country, "Nether") != NULL;
    if (m == 1 && d == 1) return "New Year";
    if (m == 2 && d == 14) return "Valentine's Day";
    if (m == 10 && d == 31) return "Halloween";
    if (m == 12 && d == 24) return "Christmas Eve";
    if (m == 12 && d == 25) return "Christmas";
    if (m == 12 && d == 31) return "New Year's Eve";
    if (m == 11 && d == 1) return "All Saints' Day";
    if (be && m == 12 && d == 6) return "Sinterklaas";
    if (be && m == 7 && d == 21 && strstr(cfg.country, "Belgi")) return "Belgian National Day";
    if (be && m == 11 && d == 11 && strstr(cfg.country, "Belgi")) return "Armistice Day";
    if (m == 5 && d == nth_sunday(y, 5, 2) && !strstr(cfg.country, "United K")) return "Mother's Day";
    if (m == 6 && d == nth_sunday(y, 6, be ? 2 : 3)) return "Father's Day";
    int em, ed;
    easter(y, &em, &ed);
    long diff = day_num(y, m, d) - day_num(y, em, ed);
    if (diff == 0) return "Easter";
    if (diff == 1) return "Easter Monday";
    if (diff == 39) return "Ascension Day";
    if (diff == 49) return "Pentecost";
    return NULL;
}

static void read_today(void)
{
    today_known = time_valid();
    if (today_known)
    {
        time_t t = time(NULL);
        struct tm tmv;
        localtime_r(&t, &tmv);
        ty = tmv.tm_year + 1900; tm_ = tmv.tm_mon + 1; td = tmv.tm_mday;
    }
    else if (ty == 0) { ty = 2026; tm_ = 1; td = 1; }
}

static void set_today(int y, int m, int d)
{
    struct tm tmv = {.tm_year = y - 1900, .tm_mon = m - 1, .tm_mday = d, .tm_hour = 12, .tm_isdst = -1};
    struct timeval tv = {.tv_sec = mktime(&tmv)};
    settimeofday(&tv, NULL);
    read_today();
}

// ---------------------------------------------------------------- little pictures

static void cake(int x, int y, uint16_t c)   // 11 x 11
{
    gfx_round_rect(x, y + 5, 11, 6, 2, c);
    gfx_rect(x + 1, y + 7, 9, 1, C_WHITE);
    gfx_rect(x + 5, y + 1, 1, 4, C_WHITE);
    gfx_rect(x + 5, y, 1, 1, C_YELLOW);
}

static void kind_icon(int kind, int x, int y)
{
    uint16_t c = kind < 0 ? C_HOLI : KIND_COL[kind];
    if (kind == CAL_BIRTHDAY) cake(x, y, c);
    else if (kind == CAL_SCHOOL) { gfx_rect(x, y + 1, 11, 9, c); gfx_rect(x + 5, y + 1, 1, 9, C_BG); }   // a book
    else if (kind == CAL_PARTY) { gfx_circle(x + 5, y + 4, 4, c); gfx_rect(x + 5, y + 8, 1, 3, C_WHITE); }   // a balloon
    else if (kind < 0) { gfx_triangle(x + 5, y, x, y + 10, x + 10, y + 10, c); }   // a little tree / flag
    else gfx_round_rect(x, y + 1, 11, 9, 3, c);
}

// events on one day: their numbers in ev[] (holiday not included)
static int events_on(int y, int m, int d, int *out, int max)
{
    int n = 0;
    for (int i = 0; i < nev && n < max; i++)
        if (cal_on_day(&ev[i], y, m, d)) out[n++] = i;
    return n;
}

// ---------------------------------------------------------------- the month

#define GX 6
#define GY 44
#define CW 28
#define CH 27

static void draw_month(void)
{
    gfx_clear(C_BG);
    char t[48];
    snprintf(t, sizeof(t), "CALENDAR - %s %d", MONTHS[sm - 1], sy);
    draw_header(t, C_ACCENT);
    for (int i = 0; i < 7; i++)
        gfx_text_center(GX + i * CW + CW / 2, 27, WD[i], F_BOLD_S, i >= 5 ? C_ORANGE : C_MUTED);
    int first = weekday(sy, sm, 1), n = mdays(sy, sm);
    for (int d = 1; d <= n; d++)
    {
        int cell = first + d - 1, cx = GX + (cell % 7) * CW, cy = GY + (cell / 7) * CH;
        bool is_today = today_known && sy == ty && sm == tm_ && d == td, chosen = d == sd;
        if (chosen) gfx_round_rect(cx + 1, cy + 1, CW - 2, CH - 2, 7, C_WHITE);
        else if (is_today) gfx_round_rect(cx + 1, cy + 1, CW - 2, CH - 2, 7, C_ACCENT);
        else gfx_round_rect(cx + 1, cy + 1, CW - 2, CH - 2, 7, C_CARD);
        if (is_today && chosen) gfx_frame(cx + 1, cy + 1, CW - 2, CH - 2, 2, C_ACCENT);
        snprintf(t, sizeof(t), "%d", d);
        uint16_t tc = chosen || is_today ? C_SEL_TEXT : (cell % 7 >= 5 ? C_ORANGE : C_TEXT);
        gfx_text_center(cx + CW / 2, cy + 4, t, F_BOLD_S, tc);
        // dots: one per event color (+ green for a holiday)
        int idx[4], k = events_on(sy, sm, d, idx, 4), dx = cx + CW / 2 - (k + (holiday(sy, sm, d) ? 1 : 0)) * 3;
        if (holiday(sy, sm, d)) { gfx_rect(dx, cy + 19, 4, 3, C_HOLI); dx += 6; }
        for (int i = 0; i < k; i++) { gfx_rect(dx, cy + 19, 4, 3, KIND_COL[ev[idx[i]].kind]); dx += 6; }
    }

    // the chosen day on the right
    int px = 206;
    gfx_round_rect(px, 28, 108, 192, 10, C_HEADER);
    snprintf(t, sizeof(t), "%d", sd);
    gfx_text_big(px + 10, 32, t, F_BOLD, C_WHITE, 2);
    gfx_text(px + 12 + gfx_text_width(t, F_BOLD) * 2, 34, WDL[weekday(sy, sm, sd)], F_SMALL, C_MUTED, 0);
    gfx_text(px + 12 + gfx_text_width(t, F_BOLD) * 2, 48, MONTHS[sm - 1], F_SMALL, C_DIM, 0);
    int y = 70;
    if (today_known)
    {
        long dd = day_num(sy, sm, sd) - day_num(ty, tm_, td);
        if (dd == 0) snprintf(t, sizeof(t), "Today");
        else if (dd == 1) snprintf(t, sizeof(t), "Tomorrow");
        else if (dd == -1) snprintf(t, sizeof(t), "Yesterday");
        else if (dd > 0) snprintf(t, sizeof(t), "In %ld days", dd);
        else snprintf(t, sizeof(t), "%ld days ago", -dd);
        gfx_text(px + 10, y, t, F_BOLD_S, dd == 0 ? C_ACCENT : C_MUTED, 0);
        y += 18;
    }
    const char *h = holiday(sy, sm, sd);
    if (h) { kind_icon(-1, px + 8, y + 2); gfx_text(px + 24, y, h, F_SMALL, C_HOLI, 82); y += 18; }
    int idx[6], k = events_on(sy, sm, sd, idx, 6);
    for (int i = 0; i < k && y < 196; i++)
    {
        kind_icon(ev[idx[i]].kind, px + 8, y + 2);
        gfx_text(px + 24, y, ev[idx[i]].name, F_SMALL, C_WHITE, 82);
        y += 18;
    }
    if (!h && !k) gfx_text(px + 10, y, "Nothing yet", F_SMALL, C_DIM, 0);
    gfx_round_rect(px + 8, 194, 92, 20, 8, C_ACCENT);
    gfx_text_center(px + 54, 197, "Click: add", F_BOLD_S, C_SEL_TEXT);

    if (!today_known)
    {
        gfx_round_rect(6, 208, 196, 14, 5, HEX(0x4A2A12));
        gfx_text_center(104, 208, "Date unknown: WiFi, or click > This is today", F_SMALL, C_ORANGE);
    }
    draw_footer("Click: this day   #: coming up   D: today");
    draw_toast();
    lcd_flush();
}

// ---------------------------------------------------------------- a list to choose from

static int pick(const char *title, const char *const *items, const uint16_t *cols, int n)
{
    int sel = 0;
    while (1)
    {
        int h = 30 + n * 24, y0 = (SCREEN_H - h) / 2;
        gfx_round_rect(46, y0 - 3, 228, h + 6, 12, C_ACCENT);
        gfx_round_rect(49, y0, 222, h, 10, C_HEADER);
        gfx_text_center(SCREEN_W / 2, y0 + 6, title, F_BOLD, C_ACCENT);
        for (int i = 0; i < n; i++)
        {
            int y = y0 + 28 + i * 24;
            bool s = i == sel;
            gfx_round_rect(58, y, 204, 21, 7, s ? C_WHITE : C_CARD);
            if (cols && cols[i]) gfx_round_rect(64, y + 6, 9, 9, 3, cols[i]);
            gfx_text(cols ? 80 : 66, y + 3, items[i], F_SMALL, s ? C_SEL_TEXT : C_WHITE, 176);
        }
        lcd_flush();
        input_event_t e = get_input();
        if (e == EV_UP) { sel = (sel + n - 1) % n; snd_move(); }
        if (e == EV_DOWN) { sel = (sel + 1) % n; snd_move(); }
        if (e == EV_SELECT) { snd_select(); return sel; }
        if (e == EV_STOP) { snd_back(); return -1; }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}

static void day_menu(void)
{
    const char *items[12];
    uint16_t cols[12];
    char lines[6][40];
    int act[12], n = 0;
    static const char *const ADD[CAL_KINDS] = {"Add a birthday", "Add an event", "Add school (test...)", "Add a party"};
    for (int k = 0; k < CAL_KINDS; k++) { items[n] = ADD[k]; cols[n] = KIND_COL[k]; act[n++] = k; }
    int idx[6], k = events_on(sy, sm, sd, idx, 6);
    for (int i = 0; i < k; i++)
    {
        snprintf(lines[i], sizeof(lines[i]), "Delete: %s", ev[idx[i]].name);
        items[n] = lines[i]; cols[n] = C_DIM; act[n++] = 100 + idx[i];
    }
    if (!today_known || !(sy == ty && sm == tm_ && sd == td)) { items[n] = "This is today"; cols[n] = C_ACCENT; act[n++] = 50; }
    char title[32];
    snprintf(title, sizeof(title), "%d %s %d", sd, MONTHS[sm - 1], sy);
    int c = pick(title, items, cols, n);
    if (c < 0) return;
    int a = act[c];
    if (a == 50) { set_today(sy, sm, sd); say("OK, the date is set"); return; }
    if (a >= 100)
    {
        int i = a - 100;
        memmove(&ev[i], &ev[i + 1], (nev - i - 1) * sizeof(cal_event_t));
        nev--;
        cal_save(ev, nev);
        snd_delete();
        return;
    }
    if (nev >= CAL_MAX) { show_message("Calendar full", "Delete some old things first.", NULL, C_ORANGE, 1800); return; }
    char name[27] = "";
    static const char *const ASK[CAL_KINDS] = {"Whose birthday?", "What happens?", "Which test / homework?", "Whose party?"};
    static const char *const HINT[CAL_KINDS] = {"Mom", "Swimming lesson", "French test", "Lisa's party"};
    if (!keyboard_input(ASK[a], "It shows on this day", name, sizeof(name) - 1, HINT[a], false) || !name[0]) return;
    cal_event_t e = {.year = a == CAL_BIRTHDAY ? 0 : sy, .mon = sm, .day = sd, .kind = a};
    snprintf(e.name, sizeof(e.name), "%s", name);
    ev[nev++] = e;
    cal_save(ev, nev);
    sfx_play((const int[]){880, 60, 1175, 60, 1568, 90, 0});
    say(a == CAL_BIRTHDAY ? "Saved: every year on this day" : "Saved!");
}

// ---------------------------------------------------------------- coming up

static void coming_up(void)
{
    int y = ty, m = tm_, d = td;
    if (!today_known) { y = sy; m = sm; d = sd; }
    // look 370 days ahead, take the first 9 things
    struct { int y, m, d, kind; const char *name; } list[9];
    int n = 0;
    for (int i = 0; i < 370 && n < 9; i++)
    {
        const char *h = holiday(y, m, d);
        if (h && n < 9) list[n++] = (typeof(list[0])){y, m, d, -1, h};
        for (int k = 0; k < nev && n < 9; k++)
            if (cal_on_day(&ev[k], y, m, d)) list[n++] = (typeof(list[0])){y, m, d, ev[k].kind, ev[k].name};
        add_days(&y, &m, &d, 1);
    }
    long base = today_known ? day_num(ty, tm_, td) : day_num(sy, sm, sd);
    while (1)
    {
        gfx_clear(C_BG);
        draw_header("COMING UP", C_ACCENT);
        for (int i = 0; i < n; i++)
        {
            int ry = 30 + i * 21;
            gfx_round_rect(8, ry, 304, 19, 6, i % 2 ? C_CARD : C_CARD2);
            kind_icon(list[i].kind, 14, ry + 4);
            gfx_text(32, ry + 2, list[i].name, F_SMALL, list[i].kind < 0 ? C_HOLI : C_WHITE, 140);
            char t[32];
            snprintf(t, sizeof(t), "%d %.3s", list[i].d, MONTHS[list[i].m - 1]);
            gfx_text(178, ry + 2, t, F_SMALL, C_MUTED, 0);
            long dd = day_num(list[i].y, list[i].m, list[i].d) - base;
            if (dd == 0) snprintf(t, sizeof(t), "TODAY!");
            else if (dd == 1) snprintf(t, sizeof(t), "tomorrow");
            else snprintf(t, sizeof(t), "in %ld days", dd);
            gfx_text(306 - gfx_text_width(t, F_BOLD_S), ry + 3, t, F_BOLD_S, dd == 0 ? C_ACCENT : dd < 7 ? C_YELLOW : C_DIM, 0);
        }
        if (!n) gfx_text_center(SCREEN_W / 2, 100, "Nothing coming up", F_BOLD, C_MUTED);
        draw_footer("Any button: back");
        lcd_flush();
        input_event_t e = get_input();
        if (e == EV_SELECT || e == EV_STOP || e == EV_START) { snd_back(); return; }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

void calendar_app(void)
{
    nev = cal_load(ev);
    read_today();
    sy = ty; sm = tm_; sd = td;
    bool dirty = true;
    int64_t last_check = 0, last_draw = 0;
    while (1)
    {
        input_event_t e = get_input();
        int oy = sy, om = sm, od = sd;
        if (e == EV_LEFT) add_days(&sy, &sm, &sd, -1);
        if (e == EV_RIGHT) add_days(&sy, &sm, &sd, 1);
        if (e == EV_UP) add_days(&sy, &sm, &sd, -7);
        if (e == EV_DOWN) add_days(&sy, &sm, &sd, 7);
        if (e == EV_OPTION) { read_today(); sy = ty; sm = tm_; sd = td; snd_select(); }
        if (e == EV_SELECT) { day_menu(); dirty = true; }
        if (e == EV_START) { snd_swipe(1); coming_up(); dirty = true; }
        if (e == EV_STOP) { snd_back(); vTaskDelay(pdMS_TO_TICKS(60)); exit_to_bootmenu(); }
        if (sm != om) { snd_swipe(sm > om || sy > oy ? 1 : -1); dirty = true; }
        else if (sd != od) { snd_move(); dirty = true; }
        // the WiFi clock arrived: jump to today once
        if (now_ms() - last_check > 1000)
        {
            last_check = now_ms();
            bool was = today_known;
            read_today();
            if (!was && today_known) { sy = ty; sm = tm_; sd = td; dirty = true; say("Got today's date from the internet"); }
        }
        if (now_ms() < toast_redraw && now_ms() - last_draw > 250) dirty = true;   // the little message comes and goes
        if (dirty) { draw_month(); dirty = false; last_draw = now_ms(); }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}
