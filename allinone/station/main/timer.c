// Timers: Stopwatch, Timer (with presets), Focus (work 25 min / break 5 min, collect tomatoes) and an Alarm clock.
// START goes to the next tab. Everything keeps running while you look at another tab.
#include "station.h"
#include "sfx.h"
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "topbar.h"

#define MAX_LAPS 30
#define TABS 4
static int64_t us(void) { return esp_timer_get_time(); }
static const uint16_t TAB_COL_[TABS] = {0, C_ORANGE, C_RED, C_PURPLE};
#define TAB_COL (tab_colors())
static const uint16_t *tab_colors(void) { static uint16_t c[TABS]; for (int i = 0; i < TABS; i++) c[i] = i ? TAB_COL_[i] : C_ACCENT; return c; }

// stopwatch
static bool sw_running;
static int64_t sw_start, sw_acc;            // microseconds
static int64_t laps[MAX_LAPS];
static int nlaps;
static int64_t sw_value(void) { return sw_acc + (sw_running ? us() - sw_start : 0); }

// timer
static int t_min = 5, t_sec = 0, t_field;   // what you set (field 0 = minutes, 1 = seconds)
static bool t_running, t_paused;
static int64_t t_end, t_left, t_total;      // microseconds
static int t_preset = -1, t_last_tick = -1;
static const struct { const char *name, *shortname; int min; } PRESETS[] = {
    {"Tea", "Tea", 3}, {"Boiled egg", "Egg", 7}, {"Game break", "Break", 10}, {"Pizza", "Pizza", 12},
    {"Power nap", "Nap", 20}, {"Homework", "Study", 25},
};
#define PRESET_N 6

// focus (work / break)
static int f_work = 25, f_break = 5, f_tomatoes;
static bool f_running, f_paused, f_on_break;
static int64_t f_end, f_left;

// alarm clock
static int a_h = 7, a_m = 0, a_field;
static bool a_on;
static int a_fired_day = -1, a_fired_min = -1;

static const char *const DONE_LINES[] = {
    "Did you remember the pizza?", "Ding ding ding! Time's up!", "Break is over - back to work!",
    "Your eggs are ready. Probably.", "Tick tock, the clock says STOP!", "Even the clock needs a break now.",
    "Time flies like an arrow. Fruit flies like a banana.", "I'm not slow, I'm on time!",
    "Why was the clock hungry? It went back four seconds!", "The timer wins again!",
};
#define DONE_N 10
static const char *const FOCUS_LINES[] = {
    "You've got this!", "Small steps, big wins.", "Phone away, brain on!", "Future you says thanks.",
    "One tomato at a time.", "Focus like a cat watching a laser.", "Be the turtle: slow and steady wins.",
};
#define FOCUS_N 7

// ---------------------------------------------------------------- drawing

// big "MM:SS" with 7-segment digits; underline = -1 none, 0 left pair, 1 right pair
static void big_time(int y, int mm, int ss, int underline, uint16_t on)
{
    const int W = 40, H = 70, T = 8, GAP = 8;
    uint16_t off = C_CARD2;
    int x = (SCREEN_W - (4 * W + 2 * GAP + 28)) / 2;
    seg_digit(x, y, W, H, T, mm / 10 % 10, on, off);
    seg_digit(x + W + GAP, y, W, H, T, mm % 10, on, off);
    int cx = x + 2 * W + GAP + 14;
    gfx_circle(cx, y + H / 3, 4, on);
    gfx_circle(cx, y + H * 2 / 3, 4, on);
    int x2 = x + 2 * W + GAP + 28;
    seg_digit(x2, y, W, H, T, ss / 10, on, off);
    seg_digit(x2 + W + GAP, y, W, H, T, ss % 10, on, off);
    if (underline == 0) gfx_round_rect(x, y + H + 5, 2 * W + GAP, 4, 2, C_YELLOW);
    if (underline == 1) gfx_round_rect(x2, y + H + 5, 2 * W + GAP, 4, 2, C_YELLOW);
}

static void tabs(int tab)
{
    gfx_clear(C_BG);   // start from an empty screen, otherwise old text stays under the new text
    gfx_rect(0, 0, SCREEN_W, 22, C_HEADER);
    gfx_rect(0, 22, SCREEN_W, 2, TAB_COL[tab]);
    gfx_text(6, 4, "TIMERS", F_BOLD_S, TAB_COL[tab], 0);
    static const char *names[TABS] = {"Stopwatch", "Timer", "Focus", "Alarm"};
    int x = 62;
    for (int i = 0; i < TABS; i++)
    {
        int w = gfx_text_width(names[i], F_SMALL) + 12;
        gfx_round_rect(x, 3, w, 16, 8, i == tab ? TAB_COL[i] : C_CARD2);
        gfx_text(x + 6, 4, names[i], F_SMALL, i == tab ? C_SEL_TEXT : C_MUTED, 0);
        // a little dot when it's running in the background
        bool run = (i == 0 && sw_running) || (i == 1 && t_running && !t_paused) || (i == 2 && f_running && !f_paused) || (i == 3 && a_on);
        if (run && i != tab) gfx_circle(x + w - 3, 5, 3, TAB_COL[i]);
        x += w + 3;
    }
}

static void fmt_dur(char *out, int len, int64_t v)
{
    int cs = (int)(v / 10000), s = cs / 100, m = s / 60;
    if (m >= 60) snprintf(out, len, "%d:%02d:%02d", m / 60, m % 60, s % 60);
    else snprintf(out, len, "%02d:%02d.%02d", m, s % 60, cs % 100);
}

static void bar(int y, int64_t done, int64_t total, uint16_t c)
{
    int w = (int)((SCREEN_W - 40) * done / (total ? total : 1));
    if (w < 0) w = 0;
    gfx_round_rect(20, y, SCREEN_W - 40, 10, 5, C_LINE);
    gfx_round_rect(20, y, w + 1, 10, 5, c);
}

static void draw_stopwatch(void)
{
    tabs(0);
    int64_t v = sw_value();
    int cs = (int)(v / 10000), s = cs / 100, m = s / 60;
    char t[16];
    if (m >= 60) { big_time(40, m / 60, m % 60, -1, sw_running ? C_ACCENT : C_TEXT); snprintf(t, sizeof(t), ":%02d", s % 60); }
    else { big_time(40, m, s % 60, -1, sw_running ? C_ACCENT : C_TEXT); snprintf(t, sizeof(t), ".%02d", cs % 100); }
    gfx_text(282, 92, t, F_BOLD, C_MUTED, 0);
    gfx_text_center(SCREEN_W / 2, 118, sw_running ? "Running..." : (v ? "Paused" : "Ready"), F_SMALL, sw_running ? C_GREEN : C_MUTED);
    if (nlaps == 0) gfx_text_center(SCREEN_W / 2, 150, "Push the stick DOWN for a lap time", F_SMALL, C_DIM);
    // laps: newest first, two columns; the fastest lap gets a star
    int best = 0;
    for (int k = 1; k < nlaps; k++)
        if (laps[k] - laps[k - 1] < laps[best] - (best ? laps[best - 1] : 0)) best = k;
    for (int i = 0; i < nlaps && i < 6; i++)
    {
        int k = nlaps - 1 - i;
        int64_t lap = laps[k] - (k ? laps[k - 1] : 0);
        char a[24], b[48];
        fmt_dur(a, sizeof(a), lap);
        snprintf(b, sizeof(b), "Lap %d  %s%s", k + 1, a, nlaps > 1 && k == best ? "  *" : "");
        int x = i < 3 ? 12 : 166, y = 140 + (i % 3) * 22;
        gfx_round_rect(x, y, 146, 20, 6, i == 0 ? C_CARD2 : C_CARD);
        gfx_text(x + 8, y + 3, b, F_SMALL, nlaps > 1 && k == best ? C_YELLOW : i == 0 ? C_WHITE : C_MUTED, 0);
    }
    draw_footer("Click: go/stop   Down: lap   Hold: reset   MENU: next");
}

static void draw_timer(void)
{
    tabs(1);
    if (t_running)
    {
        int64_t left = t_paused ? t_left : t_end - us();
        if (left < 0) left = 0;
        int s = (int)((left + 999999) / 1000000);   // round up: 0:00 only at the very end
        bool hurry = s <= 10 && !t_paused && (now_ms() / 250) % 2;
        big_time(40, s / 60, s % 60, -1, t_paused ? C_TEXT : hurry ? C_RED : C_ORANGE);
        bar(130, t_total - left, t_total, s <= 10 ? C_RED : C_ORANGE);
        char l[48];
        if (t_preset >= 0) snprintf(l, sizeof(l), "%s%s", PRESETS[t_preset].name, t_paused ? " - paused" : "");
        else snprintf(l, sizeof(l), "%s", t_paused ? "Paused - click to go on" : s <= 10 ? "Almost there!" : "Counting down...");
        gfx_text_center(SCREEN_W / 2, 150, l, F_BOLD_S, t_paused ? C_YELLOW : C_MUTED);
    }
    else
    {
        big_time(40, t_min, t_sec, t_field, C_TEXT);
        gfx_text_center(SCREEN_W / 2, 128, t_field ? "Seconds" : "Minutes", F_BOLD_S, C_YELLOW);
        gfx_text_center(SCREEN_W / 2, 148, "Up/Down: change   Left/Right: min/sec", F_SMALL, C_MUTED);
        // the presets
        int x = 12;
        for (int i = 0; i < PRESET_N; i++)
        {
            char p[8];
            snprintf(p, sizeof(p), "%d", PRESETS[i].min);
            int w = 46;
            gfx_round_rect(x, 172, w, 30, 8, i == t_preset ? C_ORANGE : C_CARD);
            gfx_text_center(x + w / 2, 174, p, F_BOLD_S, i == t_preset ? C_SEL_TEXT : C_WHITE);
            gfx_text_center(x + w / 2, 188, PRESETS[i].shortname, F_SMALL, i == t_preset ? C_SEL_TEXT : C_DIM);
            x += w + 4;
        }
    }
    draw_footer(t_running ? "Click: pause/go   Hold: stop   MENU: next" : "Click: start   MODE: presets   MENU: next");
}

static void tomato(int cx, int cy, int r, bool full)
{
    gfx_circle(cx, cy, r, full ? C_RED : C_LINE);
    uint16_t g = full ? C_GREEN : C_DIM;
    gfx_rect(cx - 6, cy - r, 12, 3, g);                   // the green leaves on top
    gfx_circle(cx - 6, cy - r + 1, 2, g);
    gfx_circle(cx + 6, cy - r + 1, 2, g);
    gfx_rect(cx - 1, cy - r - 4, 3, 5, g);                // the stem
    if (full) gfx_circle(cx - r / 3, cy - r / 3, r / 4, HEX(0xFF9C9C));
}

static void draw_focus(void)
{
    tabs(2);
    int64_t total = (int64_t)(f_on_break ? f_break : f_work) * 60000000;
    int64_t left = !f_running ? total : f_paused ? f_left : f_end - us();
    if (left < 0) left = 0;
    int s = (int)((left + 999999) / 1000000);
    uint16_t col = f_on_break ? C_GREEN : C_RED;
    big_time(34, s / 60, s % 60, -1, f_running && !f_paused ? col : C_TEXT);
    bar(116, total - left, total, col);
    gfx_text_center(SCREEN_W / 2, 132, f_on_break ? "BREAK: stretch, drink water!" : !f_running ? "Ready to focus?" :
                                       FOCUS_LINES[(unsigned)(f_tomatoes + now_ms() / 60000) % FOCUS_N], F_BOLD_S, col);
    // tomatoes collected today
    for (int i = 0; i < 8; i++) tomato(34 + i * 36, 172, 12, i < f_tomatoes);
    if (f_tomatoes > 8)
    {
        char t[12];
        snprintf(t, sizeof(t), "+%d", f_tomatoes - 8);
        gfx_text(296, 190, t, F_SMALL, C_RED, 0);
    }
    char h[64];
    if (!f_running) snprintf(h, sizeof(h), "Up/Down: work %d min   Click: start", f_work);
    else snprintf(h, sizeof(h), "Click: pause/go   Hold: stop   MENU: next");
    draw_footer(h);
}

static bool clock_now(struct tm *tm)
{
    if (!time_valid()) return false;
    time_t t = time(NULL);
    localtime_r(&t, tm);
    return true;
}

static void draw_alarm(void)
{
    tabs(3);
    big_time(40, a_h, a_m, a_field, a_on ? C_PURPLE : C_TEXT);
    struct tm tm;
    char l[64];
    if (clock_now(&tm)) snprintf(l, sizeof(l), "Now it's %02d:%02d", tm.tm_hour, tm.tm_min);
    else snprintf(l, sizeof(l), "Clock not set: open Weather once (WiFi)");
    gfx_text_center(SCREEN_W / 2, 128, l, F_SMALL, C_MUTED);
    // the on/off switch
    gfx_round_rect(SCREEN_W / 2 - 30, 150, 60, 28, 14, a_on ? C_PURPLE : C_LINE);
    gfx_circle(a_on ? SCREEN_W / 2 + 16 : SCREEN_W / 2 - 16, 164, 11, C_WHITE);
    gfx_text_center(SCREEN_W / 2, 184, a_on ? "Alarm ON (keep this app open)" : "Alarm off", F_SMALL, a_on ? C_PURPLE : C_DIM);
    draw_footer("Up/Down: change   Left/Right: h/min   Click: on/off");
}

// the top bar (all apps) shows the running timer / stopwatch: tell it after every change
static void sync_bar(void)
{
    if (t_running && !t_paused)
        topbar_set_timer((t_end - us()) / 1000, t_total / 1000, t_preset >= 0 ? PRESETS[t_preset].name : "Timer");
    else topbar_set_timer(-1, 0, NULL);
    topbar_set_stopwatch(sw_running ? sw_value() / 1000 : -1);
}

// came back to the Timer app: the timer / stopwatch kept running in the other apps
static void restore_from_bar(void)
{
    int64_t left = topbar_timer_left_ms(), sw = topbar_stopwatch_ms();
    if (left > 0 && !t_running)
    {
        t_total = topbar_timer_total_ms() * 1000;
        if (t_total < left * 1000) t_total = left * 1000;
        t_end = us() + left * 1000;
        t_running = true;
        t_paused = false;
        t_preset = -1;
        for (int i = 0; i < PRESET_N; i++) if (!strcmp(topbar_timer_name(), PRESETS[i].name)) t_preset = i;
    }
    if (sw >= 0 && !sw_running)
    {
        sw_running = true;
        sw_acc = 0;
        sw_start = us() - sw * 1000;
    }
}

// The big "TIME'S UP" moment: flashing screen + beeping until you press something.
static void alarm(const char *title)
{
    const char *line = DONE_LINES[(unsigned)(now_ms() / 1000) % DONE_N];
    int64_t start = now_ms(), last_beep = 0;
    while (now_ms() - start < 60000)
    {
        bool flash = (now_ms() / 300) % 2;
        gfx_clear(flash ? HEX(0x5C1A1A) : C_BG);
        draw_weather_icon(95, true, SCREEN_W / 2, 60, 22, flash ? HEX(0x5C1A1A) : C_BG);   // a little storm!
        gfx_text_big(SCREEN_W / 2 - gfx_text_width(title, F_BOLD), 104, title, F_BOLD, flash ? C_YELLOW : C_RED, 2);
        gfx_text_center(SCREEN_W / 2, 150, line, F_SMALL, C_WHITE);
        gfx_text_center(SCREEN_W / 2, 200, "Press any button", F_SMALL, C_MUTED);
        lcd_flush();
        if (now_ms() - last_beep > 1000)
        {
            sfx_play((const int[]){1568, 90, -1, 60, 1568, 90, -1, 60, 1568, 90, 0});
            last_beep = now_ms();
        }
        for (int i = 0; i < 5; i++)
        {
            input_event_t ev = get_input();
            if (ev != EV_NONE && ev != EV_UP && ev != EV_DOWN && ev != EV_LEFT && ev != EV_RIGHT)
            {
                snd_select();
                return;
            }
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
}

// ---------------------------------------------------------------- main loop

void timer_app(void)
{
    int tab = 0;
    int64_t last_draw = 0;
    bool dirty = true;
    topbar_own_alarm(true);   // in here the Timer app rings itself
    topbar_suppress(true);    // and shows the times itself
    restore_from_bar();
    if (t_running) tab = 1;
    while (1)
    {
        bool was_t = t_running && !t_paused, was_sw = sw_running;
        // something finished?
        if (t_running && !t_paused)
        {
            int s = (int)((t_end - us() + 999999) / 1000000);
            if (s <= 10 && s > 0 && s != t_last_tick) { t_last_tick = s; sfx_tone(s <= 3 ? 1200 : 900, 25); }   // tick tock
            if (us() >= t_end) { t_running = false; sync_bar(); tab = 1; alarm("TIME'S UP!"); dirty = true; }
        }
        if (f_running && !f_paused && us() >= f_end)
        {
            tab = 2;
            if (!f_on_break) f_tomatoes++;
            alarm(f_on_break ? "BACK TO WORK" : "BREAK TIME!");
            f_on_break = !f_on_break;
            f_end = us() + (int64_t)(f_on_break ? f_break : f_work) * 60000000;   // the next part starts by itself
            dirty = true;
        }
        struct tm tm;
        if (a_on && clock_now(&tm) && tm.tm_hour == a_h && tm.tm_min == a_m && !(a_fired_day == tm.tm_yday && a_fired_min == tm.tm_min))
        {
            a_fired_day = tm.tm_yday;
            a_fired_min = tm.tm_min;
            tab = 3;
            alarm("WAKE UP!");
            dirty = true;
        }

        input_event_t ev = get_input();
        if (ev != EV_NONE) dirty = true;
        if (ev == EV_STOP) { snd_back(); vTaskDelay(pdMS_TO_TICKS(60)); exit_to_bootmenu(); }
        if (ev == EV_START) { tab = (tab + 1) % TABS; snd_swipe(1); }
        else if (tab == 0)   // stopwatch
        {
            if (ev == EV_SELECT)
            {
                if (sw_running) { sw_acc += us() - sw_start; sw_running = false; sfx_tone(520, 40); }
                else { sw_start = us(); sw_running = true; sfx_tone(1046, 40); }
            }
            else if (ev == EV_DOWN && sw_running && nlaps < MAX_LAPS) { laps[nlaps++] = sw_value(); sfx_tone(1400, 25); }
            else if (ev == EV_SELECT_LONG) { sw_running = false; sw_acc = 0; nlaps = 0; snd_delete(); }
        }
        else if (tab == 1)   // timer
        {
            if (!t_running)
            {
                if (ev == EV_LEFT || ev == EV_RIGHT) { t_field ^= 1; snd_move(); }
                else if (ev == EV_UP || ev == EV_DOWN)
                {
                    int d = ev == EV_UP ? 1 : -1;
                    if (t_field == 0) t_min = (t_min + d + 100) % 100;
                    else t_sec = (t_sec + d + 60) % 60;
                    t_preset = -1;
                    snd_move();
                }
                else if (ev == EV_OPTION)
                {
                    t_preset = (t_preset + 1) % PRESET_N;
                    t_min = PRESETS[t_preset].min;
                    t_sec = 0;
                    snd_move();
                }
                else if (ev == EV_SELECT && (t_min || t_sec))
                {
                    t_total = (int64_t)(t_min * 60 + t_sec) * 1000000;
                    t_end = us() + t_total;
                    t_running = true;
                    t_paused = false;
                    t_last_tick = -1;
                    sfx_play((const int[]){784, 50, 1046, 80, 0});
                }
            }
            else
            {
                if (ev == EV_SELECT)
                {
                    if (t_paused) { t_end = us() + t_left; t_paused = false; sfx_tone(1046, 40); }
                    else { t_left = t_end - us(); t_paused = true; sfx_tone(520, 40); }
                }
                else if (ev == EV_SELECT_LONG) { t_running = false; snd_delete(); }
            }
        }
        else if (tab == 2)   // focus
        {
            if (!f_running)
            {
                if (ev == EV_UP && f_work < 60) { f_work += 5; snd_move(); }
                if (ev == EV_DOWN && f_work > 5) { f_work -= 5; snd_move(); }
                if (ev == EV_SELECT)
                {
                    f_running = true;
                    f_paused = false;
                    f_on_break = false;
                    f_end = us() + (int64_t)f_work * 60000000;
                    sfx_play((const int[]){660, 60, 880, 60, 1100, 90, 0});
                }
            }
            else if (ev == EV_SELECT)
            {
                if (f_paused) { f_end = us() + f_left; f_paused = false; }
                else { f_left = f_end - us(); f_paused = true; }
                sfx_tone(f_paused ? 520 : 1046, 40);
            }
            else if (ev == EV_SELECT_LONG) { f_running = false; snd_delete(); }
        }
        else   // alarm
        {
            if (ev == EV_LEFT || ev == EV_RIGHT) { a_field ^= 1; snd_move(); }
            else if (ev == EV_UP || ev == EV_DOWN)
            {
                int d = ev == EV_UP ? 1 : -1;
                if (a_field == 0) a_h = (a_h + d + 24) % 24;
                else a_m = (a_m + d * 5 + 60) % 60;
                snd_move();
            }
            else if (ev == EV_SELECT) { a_on = !a_on; a_fired_day = -1; sfx_tone(a_on ? 1046 : 520, 50); }
        }

        if (was_t != (t_running && !t_paused) || was_sw != sw_running) sync_bar();
        bool moving = (tab == 0 && sw_running) || (tab == 1 && t_running && !t_paused) || (tab == 2 && f_running && !f_paused);
        if (dirty || now_ms() - last_draw > (moving ? 30 : 400))
        {
            if (tab == 0) draw_stopwatch();
            else if (tab == 1) draw_timer();
            else if (tab == 2) draw_focus();
            else draw_alarm();
            lcd_flush();
            last_draw = now_ms();
            dirty = false;
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}
