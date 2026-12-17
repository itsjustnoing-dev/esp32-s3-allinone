// The quick panel: see quick.h.
#include "quick.h"
#include "board.h"
#include "lcd.h"
#include "gfx.h"
#include "theme.h"
#include "input.h"
#include "touch.h"
#include "syscfg.h"
#include "bgmusic.h"
#include "pad.h"
#include "online.h"
#if HAVE_ONLINE
#include "wlan.h"
#endif
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static void speaker(int cx, int cy, int v, uint16_t c)
{
    gfx_rect(cx - 7, cy - 2, 4, 5, c);
    gfx_triangle(cx - 5, cy, cx + 1, cy - 6, cx + 1, cy + 6, c);
    if (!v) gfx_line(cx + 3, cy - 4, cx + 8, cy + 4, 2, HEX(0xFF5C5C));
    else
    {
        gfx_arc(cx - 1, cy, 6, 2, 50, 130, c);
        if (v > 50) gfx_arc(cx - 1, cy, 9, 2, 50, 130, c);
    }
}
static void sun(int cx, int cy, uint16_t c)
{
    static const int8_t d[8][2] = {{7, 0}, {5, 5}, {0, 7}, {-5, 5}, {-7, 0}, {-5, -5}, {0, -7}, {5, -5}};
    gfx_circle(cx, cy, 4, c);
    for (int i = 0; i < 8; i++) gfx_rect(cx - 1 + d[i][0], cy - 1 + d[i][1], 2, 2, c);
}

void quick_levels(int x, int y, uint16_t col)
{
    char t[8];
    int v = sys_volume();
    speaker(x + 8, y + 8, v, col);
    snprintf(t, sizeof(t), "%d", v);
    gfx_text(x + 20, y + 1, t, &font_small, col, 0);
#if CONFIG_IDF_TARGET_ESP32P4
    sun(x + 51, y + 8, col);
    snprintf(t, sizeof(t), "%d", sys_get(SYS_BRIGHT));
    gfx_text(x + 61, y + 1, t, &font_small, col, 0);
#endif
}

bool quick_pull(void)
{
    static bool down, from_top;
    static int y0;
    int x, y;
    if (!touch_read(&x, &y)) { down = false; return false; }
    if (!down) { down = true; y0 = y; from_top = y < 26; }
    if (!from_top || y - y0 < 36) return false;
    from_top = false;
    return true;
}

#define SLIDER_H 34
static void slider(int x, int y, int w, int v, bool hl, bool is_sun, uint16_t accent)
{
    if (hl) gfx_round_rect(x - 3, y - 3, w + 6, SLIDER_H + 6, 14, HEX(0xFFFFFF));
    gfx_round_rect(x, y, w, SLIDER_H, 11, th.card2);
    int fw = SLIDER_H + (w - SLIDER_H) * v / 100;
    uint16_t c = is_sun ? HEX(0xFFC83D) : accent;
    gfx_round_rect(x, y, fw, SLIDER_H, 11, c);
    uint16_t k = HEX(0x10141C);
    if (is_sun) sun(x + 17, y + SLIDER_H / 2, k);
    else speaker(x + 16, y + SLIDER_H / 2, v, k);
    char t[8];
    snprintf(t, sizeof(t), "%d%%", v);
    int tw = gfx_text_width(t, &font_bold);
    gfx_text(x + w - 10 - tw, y + 8, t, &font_bold, fw > w - 10 - tw / 2 ? k : th.bright, 0);
}

static void set_level(int row, int v, bool step)
{
    static int64_t blip;
    if (row == 0)
    {
        int was = sys_volume();
        v = v < 0 ? 0 : v > 100 ? 100 : v;
        sys_volume_set(v);
        int64_t now = esp_timer_get_time();
        if (v != was && (step || now - blip > 250000)) { blip = now; bgm_blip(); }   // hear how loud it is
    }
    else
    {
        sys_set_soon(SYS_BRIGHT, v < 10 ? 10 : v > 100 ? 100 : v);
        sys_backlight();
    }
}

int quick_panel(uint16_t accent, bool *light_on)
{
#if CONFIG_IDF_TARGET_ESP32P4
    const int LEVELS = 2;
#else
    const int LEVELS = 1;          // (the old board can't dim its screen)
#endif
    int W = lcd_width(), H = lcd_height();
    size_t size = W * H * 2;
    uint16_t *back = heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
    if (!back) return QP_NONE;
    memcpy(back, lcd_framebuffer(), size);
    const int X = 8, PW = W - 16, SX = X + 12, SW = PW - 24;
    const int Y1 = 34, Y2 = Y1 + SLIDER_H + 10, YT = Y1 + LEVELS * (SLIDER_H + 10) + 2, PH = YT + 62;
    int row = 0, col = 0, result = -1, drag = -1, x0 = 0, y0 = 0, tx = 0, ty = 0;
    bool was_down = true, moved = true;            // (the finger that opened it doesn't count)
    for (int slide = 4; result < 0;)
    {
        // ---- draw
        memcpy(lcd_framebuffer(), back, size);
        int dy = -slide * 24;                      // it slides in
        if (slide > 0) slide--;
        gfx_shade(0, 0, W, H, 130);
        gfx_round_rect(X, 4 + dy, PW, PH, 16, th.card);
        gfx_text(X + 14, 11 + dy, "Volume & light", &font_bold_s, th.bright, 0);
        char net[48] = "";
#if HAVE_ONLINE
        if (net_connected()) snprintf(net, sizeof(net), "%s", net_ssid());
        else snprintf(net, sizeof(net), "%s", net_ready() ? "no WiFi" : "WiFi off");
#endif
        int nw = gfx_text_width(net, &font_small);
        if (nw > 110) nw = 110;
        gfx_text(X + PW - 14 - nw, 11 + dy, net, &font_small, th.dim, 110);
        slider(SX, Y1 + dy, SW, sys_volume(), row == 0, false, accent);
        if (LEVELS > 1) slider(SX, Y2 + dy, SW, sys_get(SYS_BRIGHT), row == 1, true, accent);
        static const char *const N[4] = {"WiFi", "Light", "Record", "Settings"};
        for (int i = 0; i < 4; i++)
        {
            int cx = SX + SW * (2 * i + 1) / 8, cy = YT + 18 + dy;
            bool hl = row == LEVELS && col == i;
            bool on = i == 1 ? light_on && *light_on : i == 0 ?
#if HAVE_ONLINE
                net_connected()
#else
                false
#endif
                : false;
            if (hl) gfx_circle(cx, cy, 20, HEX(0xFFFFFF));
            gfx_circle(cx, cy, 17, on ? accent : th.card2);
            uint16_t c = on ? th.on_accent : th.bright;
            if (i == 0) { for (int k = 0; k < 4; k++) gfx_rect(cx - 8 + k * 4, cy + 6 - (k + 1) * 3, 3, (k + 1) * 3, c); }
            else if (i == 1) { gfx_round_rect(cx - 3, cy - 2, 7, 11, 2, c); gfx_triangle(cx - 7, cy - 8, cx + 7, cy - 8, cx, cy + 3, c); }
            else if (i == 2) { gfx_round_rect(cx - 3, cy - 9, 7, 12, 3, HEX(0xFF5C5C)); gfx_arc(cx, cy - 2, 8, 2, 95, 265, c); gfx_rect(cx - 1, cy + 5, 2, 4, c); }
            else { for (int k = 0; k < 3; k++) { gfx_rect(cx - 8, cy - 6 + k * 6, 16, 2, c); gfx_circle(cx - 4 + k * 4, cy - 5 + k * 6, 3, c); } }
            gfx_text_center(cx, YT + 38 + dy, N[i], &font_small, hl ? th.bright : th.text);
        }
        lcd_flush();

        // ---- keys
        input_event_t ev = input_poll();
        if (pad_star() || ev == EV_STOP || ev == EV_OPTION || ev == EV_EXIT || ev == EV_SELECT_LONG) result = QP_NONE;
        if (ev == EV_UP && row > 0) row--;
        if (ev == EV_DOWN && row < LEVELS) row++;
        if (ev == EV_LEFT || ev == EV_RIGHT)
        {
            int d = ev == EV_RIGHT ? 1 : -1;
            if (row == 0) set_level(0, sys_volume() + d * 5, true);
            else if (row < LEVELS) set_level(1, sys_get(SYS_BRIGHT) + d * 10, true);
            else col = (col + d + 4) % 4;
        }
        int press = ev == EV_SELECT && row == LEVELS ? col : -1;
        if (ev == EV_SELECT && row == 0) { static int old = 50; int v = sys_volume(); set_level(0, v ? 0 : old, true); if (v) old = v; }   // mute

        // ---- touch: slide the sliders, tap the buttons, tap outside = close
        bool down = touch_read(&tx, &ty);
        if (down && !was_down)
        {
            x0 = tx; y0 = ty; moved = false;
            drag = ty >= Y1 - 4 && ty < Y1 + SLIDER_H + 5 ? 0 : LEVELS > 1 && ty >= Y2 - 5 && ty < Y2 + SLIDER_H + 4 ? 1 : -1;
            if (drag >= 0) row = drag;
        }
        if (down && drag >= 0) set_level(drag, (tx - SX - SLIDER_H / 2) * 100 / (SW - SLIDER_H), false);
        if (down && drag < 0 && !moved && y0 - ty > 40) { moved = true; result = QP_NONE; }   // push it back up
        if (!down && was_down && !moved && drag < 0)
        {
            if (y0 > PH + 8) result = QP_NONE;
            else if (y0 >= YT - 4) press = (x0 - SX) * 4 / SW;
        }
        if (!down) drag = -1;
        was_down = down;
        if (press >= 0 && press < 4) result = QP_WIFI + press;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    memcpy(lcd_framebuffer(), back, size);
    free(back);
    for (int i = 0; i < 60 && touch_read(&tx, &ty); i++) vTaskDelay(pdMS_TO_TICKS(10));
    for (int i = 0; i < 4; i++) { touch_tap(&tx, &ty); vTaskDelay(pdMS_TO_TICKS(5)); }
    return result;
}
