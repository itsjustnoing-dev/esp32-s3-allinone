// Weather Station app: five pages you swipe through with a finger or the joystick (left / right):
//   1. Clock + weather now   2. The next 24 hours   3. The week   4. Wind + air   5. Sun + moon
// # = settings, A or a tap = update the weather (or the WiFi list when offline), B = back to the home screen.
#include "station.h"
#include "topbar.h"
#include "transition.h"
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "esp_heap_caps.h"
#include "nvs_flash.h"
#include "sfx.h"
#include <time.h>

int64_t now_ms(void) { return esp_timer_get_time() / 1000; }

void exit_to_bootmenu(void)
{
    trans_home();   // the app darkens, the "Home" card zooms in
    const esp_partition_t *bm = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, NULL);
    if (bm) esp_ota_set_boot_partition(bm);
    esp_restart();
}

bool key_c_own;
input_event_t get_input(void)
{
    static bool in_wifi;
    input_event_t ev = input_poll();
    if (ev == EV_EXIT) exit_to_bootmenu();
    if (ev == EV_C && !key_c_own) ev = EV_STOP;
    if (ev != EV_NONE) { tap_clear(); return ev; }
    ev = touch_gesture();
    if (ev == EV_TAP && tap_y < 24)
    {
        // the top bar: the WiFi bars open the WiFi list, the arrow on the left goes back
        if (tap_x >= SCREEN_W - 46 && net_ready() && !in_wifi)
        {
            snd_select();
            in_wifi = true;
            wifi_screen();
            in_wifi = false;
            tap_clear();                                    // (the screen below draws itself again)
        }
        else if (tap_x < 44) { tap_x = tap_y = TAP_BACK; return EV_STOP; }
    }
    return ev;
}

// ---------------------------------------------------------------- shared drawing helpers

void draw_header(const char *title, uint16_t accent)
{
    gfx_rect(0, 0, SCREEN_W, 22, C_HEADER);
    gfx_line_glow(22, accent);
    int x = 8;
    if (touch_ready())                                      // a tap on the arrow = back
    {
        gfx_line(13, 6, 8, 11, 2, accent);
        gfx_line(8, 11, 13, 16, 2, accent);
        x = 22;
    }
    gfx_text(x, 5, title, F_BOLD_S, accent, time_valid() ? 110 : 200);   // (the clock sits in the middle)
    if (net_ready()) draw_wifi(SCREEN_W - 26, 3);           // the WiFi bars on the right (tap = the WiFi list)
}

void draw_wifi(int x, int y) { wifi_icon(x, y, net_level(), net_conn_state() == CONN_BUSY, C_WHITE, HEX(0x7C86A0)); }

void draw_footer(const char *hint)
{
    gfx_rect(0, SCREEN_H - 16, SCREEN_W, 16, C_HEADER);
    gfx_text_center(SCREEN_W / 2, SCREEN_H - 15, hint, F_SMALL, C_MUTED);
}

void wifi_bars(int x, int y, int rssi, uint16_t on, uint16_t off)
{
    wifi_icon(x, y - 1, wifi_bars_of(rssi), false, on, off);
}

void fmt_temp(char *out, int len, float c, bool unit, bool decimal)
{
    float v = cfg.fahrenheit ? c * 9 / 5 + 32 : c;
    if (decimal) snprintf(out, len, "%.1f°%s", v, unit ? (cfg.fahrenheit ? "F" : "C") : "");
    else snprintf(out, len, "%d°%s", (int)(v + (v < 0 ? -0.5f : 0.5f)), unit ? (cfg.fahrenheit ? "F" : "C") : "");
}

void draw_spinner(int cx, int cy, int r, uint16_t color)
{
    int t = (int)(now_ms() / 90) % 8;
    static const int dx[8] = {0, 7, 10, 7, 0, -7, -10, -7}, dy[8] = {-10, -7, 0, 7, 10, 7, 0, -7};
    for (int i = 0; i < 8; i++)
    {
        int k = (i - t + 8) % 8;
        gfx_circle(cx + dx[i] * r / 10, cy + dy[i] * r / 10, k == 0 ? 3 : 2, k < 3 ? color : C_LINE);
    }
}

static char toast_text[48];
static int64_t toast_until;

void toast(const char *msg)
{
    strlcpy(toast_text, msg, sizeof(toast_text));
    toast_until = now_ms() + 1800;
}

void draw_toast(void)
{
    if (now_ms() > toast_until) return;
    int w = gfx_text_width(toast_text, F_NORMAL) + 24;
    gfx_round_rect((SCREEN_W - w) / 2, 190, w, 26, 13, C_ACCENT);
    gfx_text_center(SCREEN_W / 2, 194, toast_text, F_NORMAL, C_SEL_TEXT);
}

void show_message(const char *title, const char *line1, const char *line2, uint16_t color, int ms)
{
    gfx_clear(C_BG);
    gfx_round_rect(20, 64, SCREEN_W - 40, 112, 14, color);
    gfx_round_rect(23, 67, SCREEN_W - 46, 106, 12, C_HEADER);
    gfx_text_center(SCREEN_W / 2, 82, title, F_BOLD, color);
    if (line1) gfx_text_center(SCREEN_W / 2, 112, line1, F_NORMAL, C_TEXT);
    if (line2) gfx_text_center(SCREEN_W / 2, 136, line2, F_SMALL, C_MUTED);
    lcd_flush();
    int64_t end = now_ms() + ms;
    while (now_ms() < end)
    {
        input_event_t ev = get_input();
        if ((ms > 1500 && (ev == EV_SELECT || ev == EV_STOP)) || ev == EV_TAP) break;   // long messages can be skipped
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

// ---------------------------------------------------------------- page sliding

static uint16_t *buf_old, *buf_new;

static void slide_to(int from, int to, int dir)
{
    if (!buf_old || !buf_new) return;
    memcpy(buf_old, lcd_framebuffer(), SCREEN_W * SCREEN_H * 2);
    lcd_set_target(buf_new);
    draw_page(to);
    lcd_set_target(NULL);
    uint16_t *fb = lcd_framebuffer();
    const int steps = 9;
    for (int s = 1; s <= steps; s++)
    {
        float p = (float)s / steps;
        p = 1 - (1 - p) * (1 - p) * (1 - p);   // ease out: fast first, slow at the end
        int off = (int)(p * SCREEN_W);
        for (int y = 0; y < SCREEN_H; y++)
        {
            uint16_t *row = fb + y * SCREEN_W, *a = buf_old + y * SCREEN_W, *b = buf_new + y * SCREEN_W;
            if (dir > 0)   // new page comes in from the right
            {
                memcpy(row, a + off, (SCREEN_W - off) * 2);
                memcpy(row + SCREEN_W - off, b, off * 2);
            }
            else
            {
                memcpy(row, b + SCREEN_W - off, off * 2);
                memcpy(row + off, a, (SCREEN_W - off) * 2);
            }
        }
        lcd_flush();
    }
    (void)from;
}

// ---------------------------------------------------------------- main

void app_main(void)
{
    // power-on always starts in the Boot Manager
    const esp_partition_t *bm = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, NULL);
    if (bm && esp_ota_get_boot_partition() != bm) esp_ota_set_boot_partition(bm);

    if (nvs_flash_init() != ESP_OK) { nvs_flash_erase(); nvs_flash_init(); }
    topbar_init();

    // Which tool did the Boot Manager ask for? (Weather Station, AI Assistant, Timer or File Explorer)
    int32_t mode = MODE_WEATHER;
    nvs_handle_t h;
    if (nvs_open("bootmenu", NVS_READWRITE, &h) == ESP_OK)
    {
        nvs_get_i32(h, "mode", &mode);
        nvs_erase_key(h, "mode");
        nvs_commit(h);
        nvs_close(h);
    }

    lcd_init();
    input_init();
    static const char *const names[12] = {"Weather Station", "AI Assistant", "Timer", "File Explorer", "Browser", "Terminal",
                                         "Calendar", "PC Transfer", "WiFi", "Radio", "World Clock", "Money"};
    static const char *const subs[12] = {"Warming up the thermometer...", "Waking up Sparky...", "Winding up the clock...",
                                        "Dusting off the folders...", "Connecting to the internet...", "Booting the shell...",
                                        "Flipping to today...", "Opening the doors for your files...", "Looking for networks...",
                                        "Warming up the antenna...", "Looking around the world...", "Counting the coins..."};
    if (mode < 0 || mode > 11) mode = MODE_WEATHER;
    gfx_clear(C_BG);
    gfx_text_center(SCREEN_W / 2, 100, names[mode], F_BOLD, C_ACCENT);
    gfx_text_center(SCREEN_W / 2, 124, subs[mode], F_SMALL, C_MUTED);
    lcd_flush();

    storage_init();
    sd_mount();
    config_load();
    sfx_init();
    sfx_set_enabled(cfg.sound);
    touch_init();
    if (mode != MODE_WIFI) tune_hello();
    if (mode != MODE_FILES && mode != MODE_TIMER) net_init(mode == MODE_WEATHER);   // the timer and files work without WiFi
    if (mode == MODE_WIFI)                                  // the WiFi bars on the home screen: only the list
    {
        if (!net_ready()) show_message("WiFi is off", "Switch it on in Settings > Modules", NULL, C_ORANGE, 2500);
        else wifi_screen();
        exit_to_bootmenu();
    }
    if (mode == MODE_RADIO) radio_app();
    if (mode == MODE_WORLD) world_app();
    if (mode == MODE_MONEY) money_app();
    if (mode == MODE_AI) ai_app();
    if (mode == MODE_TIMER) timer_app();
    if (mode == MODE_FILES) files_app();
    if (mode == MODE_BROWSER) browser_app();
    if (mode == MODE_TERMINAL) terminal_app();
    if (mode == MODE_CALENDAR) calendar_app();
    if (mode == MODE_UPLOAD) upload_app();

    buf_old = heap_caps_malloc(SCREEN_W * SCREEN_H * 2, MALLOC_CAP_SPIRAM);
    buf_new = heap_caps_malloc(SCREEN_W * SCREEN_H * 2, MALLOC_CAP_SPIRAM);

    int page = 0;
    int64_t last_draw = 0;
    bool dirty = true, stick_free = true;
    bool was_connected = false, tune_wanted = true;   // play a weather tune for the first weather
    int64_t last_fetch = 0;
    int last_chime_hour = -1;
    while (1)
    {
        // ---- sounds for things that happen by themselves
        bool on = net_connected();
        if (on != was_connected)
        {
            if (on) { tune_connected(); toast("Online! Getting the weather..."); }
            else { tune_offline(); toast("WiFi lost... trying again"); }
            was_connected = on;
            dirty = true;
        }
        weather_t w;
        if (weather_get(&w) && w.fetched_ms != last_fetch)
        {
            if (tune_wanted || last_fetch == 0) { tune_weather(w.code, w.is_day); tune_wanted = false; }
            last_fetch = w.fetched_ms;
            dirty = true;
        }
        if (cfg.chime && time_valid())
        {
            time_t t = time(NULL);
            struct tm tm;
            localtime_r(&t, &tm);
            if (tm.tm_min == 0 && tm.tm_hour != last_chime_hour)
            {
                last_chime_hour = tm.tm_hour;
                // a cuckoo for every hour, like a real cuckoo clock - but the bird sleeps at night
                if (tm.tm_hour >= 8 && tm.tm_hour <= 21)
                {
                    int h = tm.tm_hour % 12 ? tm.tm_hour % 12 : 12;
                    tune_cuckoo(h);
                    toast(h == 1 ? "Cuckoo!" : "Cuckoo! Cuckoo!");
                }
            }
            else if (tm.tm_min != 0) last_chime_hour = -1;
        }

        input_event_t ev = get_input();
        if (input_dir_now() == EV_NONE) stick_free = true;
        if (ev == EV_STOP) { snd_back(); vTaskDelay(pdMS_TO_TICKS(60)); exit_to_bootmenu(); }
        if (touch_ready() && ev != EV_NONE) stick_free = stick_free || input_dir_now() == EV_NONE;   // (a swipe is always "free")
        if ((ev == EV_RIGHT || ev == EV_LEFT) && stick_free)
        {
            stick_free = false;   // one swipe per push: let the stick go back to the middle first
            int dir = ev == EV_RIGHT ? 1 : -1;
            int to = (page + dir + PAGE_COUNT) % PAGE_COUNT;
            snd_swipe(dir);
            slide_to(page, to, dir);
            page = to;
            dirty = true;
        }
        else if (ev == EV_START || ev == EV_SELECT_LONG)
        {
            snd_select();
            settings_screen();
            dirty = true;
        }
        else if (ev == EV_SELECT || (ev == EV_TAP && tap_y > 24))
        {
            snd_select();
            if (page_link_active()) wifi_screen();
            else { weather_refresh(); tune_wanted = true; toast("Asking the clouds..."); }
            dirty = true;
        }
        else if (ev == EV_OPTION)
        {
            snd_select();
            weather_refresh();
            tune_wanted = true;
            toast("Asking the clouds...");
            dirty = true;
        }

        // redraw a few times a second (clock, spinner, new sensor values)
        if (dirty || now_ms() - last_draw > 250)
        {
            draw_page(page);
            draw_toast();
            lcd_flush();
            last_draw = now_ms();
            dirty = false;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
