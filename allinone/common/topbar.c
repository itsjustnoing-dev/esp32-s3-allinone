// The top bar (see topbar.h). Drawn with the program's own gfx functions (every program has the same gfx.h).
#include "theme.h"
#include "topbar.h"
#include "syscfg.h"
#include "lcd.h"
#include "gfx.h"
#undef SCREEN_W
#undef SCREEN_H
#define SCREEN_W lcd_width()
#define SCREEN_H lcd_height()
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_private/esp_clk.h"
#include "esp_heap_caps.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "esp_log.h"


extern const font_t font_VeraBold11, font_DejaVu12;
#define F_PILL (&font_VeraBold11)
#define F_TINY (&font_DejaVu12)

#define BANNER_H 34
#define PILL_H 18

static int64_t t_end_us;          // RTC time when the countdown ends (0 = none)
static int64_t sw_start_us;       // RTC time when the stopwatch started (0 = none)
static char t_name[20];
static int64_t t_total_ms;
static bool no_clock, suppressed;
static char music[28];
static volatile bool alarm_on, own_alarm;
static volatile int64_t alarm_until;
static char alarm_name[20];
static uint16_t *saved;
static int saved_rows, saved_x0, saved_x1;

uint64_t topbar_now_us(void) { return esp_clk_rtc_time(); }

__attribute__((weak)) void topbar_beep(void) {}

static void save_state(void)
{
    nvs_handle_t h;
    if (nvs_open("bar", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_i64(h, "t_end", t_end_us);
    nvs_set_i64(h, "sw", sw_start_us);
    nvs_set_i64(h, "total", t_total_ms);
    nvs_set_str(h, "name", t_name);
    nvs_commit(h);
    nvs_close(h);
}

static void load_state(void)
{
    nvs_handle_t h;
    if (nvs_open("bar", NVS_READONLY, &h) != ESP_OK) return;
    size_t len = sizeof(t_name);
    nvs_get_i64(h, "t_end", &t_end_us);
    nvs_get_i64(h, "sw", &sw_start_us);
    nvs_get_i64(h, "total", &t_total_ms);
    if (nvs_get_str(h, "name", t_name, &len) != ESP_OK) t_name[0] = 0;
    nvs_close(h);
    int64_t now = topbar_now_us();
    // after the power was off the RTC clock starts at 0 again: old timers make no sense any more
    if (t_end_us && t_end_us - now > 24LL * 3600 * 1000000) t_end_us = 0;
    if (sw_start_us > now) sw_start_us = 0;
}

void topbar_set_timer(int64_t left_ms, int64_t total_ms, const char *name)
{
    t_end_us = left_ms < 0 ? 0 : (int64_t)topbar_now_us() + left_ms * 1000;
    ESP_LOGI("topbar", "timer: %lld ms left (rtc %llu)", left_ms, topbar_now_us());
    t_total_ms = total_ms;
    snprintf(t_name, sizeof(t_name), "%s", name ? name : "Timer");
    save_state();
}

void topbar_set_stopwatch(int64_t ms)
{
    sw_start_us = ms < 0 ? 0 : (int64_t)topbar_now_us() - ms * 1000;
    if (ms >= 0 && !sw_start_us) sw_start_us = 1;
    save_state();
}

int64_t topbar_timer_total_ms(void) { return t_total_ms; }
const char *topbar_timer_name(void) { return t_name; }
void topbar_hide_clock(bool hide) { no_clock = hide; }
void topbar_suppress(bool hide) { suppressed = hide; }

int64_t topbar_timer_left_ms(void)
{
    if (!t_end_us) return -1;
    int64_t l = (t_end_us - (int64_t)topbar_now_us()) / 1000;
    return l < 0 ? 0 : l;
}

int64_t topbar_stopwatch_ms(void) { return sw_start_us ? ((int64_t)topbar_now_us() - sw_start_us) / 1000 : -1; }
void topbar_own_alarm(bool yes) { own_alarm = yes; }

void topbar_music(const char *title)
{
    snprintf(music, sizeof(music), "%s", title ? title : "");   // (only in this program: the music plays here)
}

// watches the countdown in the background, in every program
static void watch_task(void *arg)
{
    int64_t last_beep = 0;
    while (1)
    {
        int64_t now = topbar_now_us();
        if (t_end_us && now >= t_end_us && !own_alarm)
        {
            snprintf(alarm_name, sizeof(alarm_name), "%s", t_name[0] ? t_name : "Timer");
            t_end_us = 0;
            save_state();
            alarm_until = now + 60LL * 1000000;
            alarm_on = true;
            last_beep = 0;
            ESP_LOGI("topbar", "TIME'S UP: %s", alarm_name);
        }
        if (alarm_on)
        {
            if (now > alarm_until) alarm_on = false;
            else if (now - last_beep > 1000000) { topbar_beep(); last_beep = now; }
        }
        vTaskDelay(pdMS_TO_TICKS(150));
    }
}

void topbar_init(void)
{
    theme_load();   // every program calls topbar_init at the start: a good moment to read Dark / Light + color
    static bool done;
    if (done) return;
    done = true;
    nvs_flash_init();   // (fine if the program did it already)
    load_state();
    // the clock: the time zone the Weather Station saved
    nvs_handle_t h;
    char tz[48];
    size_t len = sizeof(tz);
    if (!getenv("TZ") && nvs_open("sys", NVS_READONLY, &h) == ESP_OK)
    {
        if (nvs_get_str(h, "tz", tz, &len) == ESP_OK) { setenv("TZ", tz, 1); tzset(); }
        nvs_close(h);
    }
    saved = heap_caps_malloc(SCREEN_W * BANNER_H * 2, MALLOC_CAP_SPIRAM);
    ESP_LOGI("topbar", "start: timer %lld ms left, stopwatch %lld ms, music '%s', mode %d, rtc %llu us, buffer %p",
             topbar_timer_left_ms(), topbar_stopwatch_ms(), music, sys_get(SYS_TOPBAR), topbar_now_us(), saved);
    xTaskCreate(watch_task, "topbar", 3072, NULL, 3, NULL);
}

bool topbar_alarm_on(void) { return alarm_on; }

int topbar_filter(int ev)
{
    if (ev && alarm_on) { alarm_on = false; ESP_LOGI("topbar", "banner closed by button %d", ev); return 0; }
    return ev;
}

// ------------------------------------------------------------------ drawing

static void fmt_ms(char *out, int len, int64_t ms)
{
    int s = (int)(ms / 1000);
    if (s >= 3600) snprintf(out, len, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
    else snprintf(out, len, "%d:%02d", s / 60, s % 60);
}

static void stopwatch_icon(int x, int y, uint16_t c, uint16_t bg)
{
    gfx_circle(x + 5, y + 7, 5, c);
    gfx_circle(x + 5, y + 7, 3, bg);
    gfx_rect(x + 4, y, 3, 2, c);
    gfx_rect(x + 5, y + 4, 1, 4, c);
}

static void note_icon(int x, int y, uint16_t c)
{
    gfx_circle(x + 3, y + 10, 3, c);
    gfx_rect(x + 5, y + 1, 2, 10, c);
    gfx_rect(x + 5, y + 1, 5, 2, c);
}

bool topbar_overlay_begin(void)
{
    uint16_t *fb = lcd_framebuffer();
    if (!fb || !saved) return false;
    int mode = sys_get(SYS_TOPBAR);
    bool banner = alarm_on;
    int64_t left = topbar_timer_left_ms(), sw = topbar_stopwatch_ms();
    bool clock_ok = time(NULL) > 1700000000;
    if (!banner && (suppressed || mode == 2 || (mode == 0 && left < 0 && sw < 0 && !music[0]) || (mode == 1 && (!clock_ok || no_clock) && left < 0 && sw < 0 && !music[0])))
        return false;

    // what goes in the pill
    char clk[8] = "", tmr[16] = "";
    if (mode == 1 && clock_ok && !no_clock)
    {
        time_t t = time(NULL);
        struct tm tm;
        localtime_r(&t, &tm);
        snprintf(clk, sizeof(clk), "%02d:%02d", tm.tm_hour, tm.tm_min);
    }
    if (left >= 0) fmt_ms(tmr, sizeof(tmr), left + 999);
    else if (sw >= 0) fmt_ms(tmr, sizeof(tmr), sw);
    int w = 12;
    if (clk[0]) w += gfx_text_width(clk, F_PILL) + 8;
    if (tmr[0]) w += 14 + gfx_text_width(tmr, F_PILL) + 8;
    if (music[0]) w += 14;
    int rows = banner ? BANNER_H : PILL_H + 3;
    saved_x0 = banner ? 0 : (SCREEN_W - w) / 2 - 2;
    saved_x1 = banner ? SCREEN_W : saved_x0 + w + 4;
    if (saved_x0 < 0) saved_x0 = 0;
    if (saved_x1 > SCREEN_W) saved_x1 = SCREEN_W;
    saved_rows = rows;
    for (int y = 0; y < rows; y++)
        memcpy(saved + y * SCREEN_W + saved_x0, fb + y * SCREEN_W + saved_x0, (saved_x1 - saved_x0) * 2);

    if (banner)
    {
        bool flash = (topbar_now_us() / 400000) % 2;
        uint16_t bg = flash ? HEX(0xD8322E) : HEX(0xF08A24);
        gfx_rect(0, 0, SCREEN_W, BANNER_H - 2, bg);
        gfx_rect(0, BANNER_H - 2, SCREEN_W, 2, HEX(0x000000));
        // a ringing alarm clock
        gfx_circle(20, 16, 10, HEX(0xFFFFFF));
        gfx_circle(20, 16, 7, bg);
        gfx_rect(19, 10, 2, 7, HEX(0xFFFFFF));
        gfx_rect(20, 15, 5, 2, HEX(0xFFFFFF));
        gfx_circle(12, 6, 3, HEX(0xFFFFFF));
        gfx_circle(28, 6, 3, HEX(0xFFFFFF));
        char t[48];
        snprintf(t, sizeof(t), "TIME'S UP!  %s", alarm_name);
        gfx_text(38, 3, t, F_PILL, HEX(0xFFFFFF), SCREEN_W - 44);
        gfx_text(38, 17, "press any button", F_TINY, HEX(0xFFF1D6), 0);
        return true;
    }
    uint16_t bg = th.light ? HEX(0xFFFFFF) : HEX(0x101826), line = left >= 0 && left < 10000 ? HEX(0xFF5050) : th.accent;
    int x = saved_x0 + 2;
    gfx_round_rect(x - 1, 1, w + 2, PILL_H + 2, 10, line);
    gfx_round_rect(x, 2, w, PILL_H, 9, bg);
    x += 6;
    if (clk[0]) { x = gfx_text(x, 4, clk, F_PILL, th.light ? HEX(0x0F1621) : HEX(0xFFFFFF), 0) + 8; }
    if (tmr[0])
    {
        uint16_t c = left >= 0 ? (left < 10000 ? HEX(0xFF6868) : HEX(0xFFB454)) : HEX(0x5AA9FF);
        stopwatch_icon(x, 4, c, bg);
        x = gfx_text(x + 14, 4, tmr, F_PILL, c, 0) + 8;
    }
    if (music[0]) note_icon(x, 4, HEX(0xFF7EB6));
    return true;
}

void topbar_overlay_end(void)
{
    uint16_t *fb = lcd_framebuffer();
    if (!fb || !saved || !saved_rows) return;
    for (int y = 0; y < saved_rows; y++)
        memcpy(fb + y * SCREEN_W + saved_x0, saved + y * SCREEN_W + saved_x0, (saved_x1 - saved_x0) * 2);
    saved_rows = 0;
}
