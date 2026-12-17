// XPT2046 resistive touch screen.
// Wiring: T_CS = GPIO16, T_CLK = GPIO12, T_DIN = GPIO11, T_DO = GPIO13 (same wires as the screen),
// T_IRQ = GPIO17 (not needed: we measure the pressure instead).
#include "touch.h"
#include "touchcore.h"
#include "devtest.h"
#include "topbar.h"
#include "games.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include "driver/spi_master.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"

static spi_device_handle_t dev;
static bool ok;

// screen x = a*rx + b*ry + c, screen y = d*rx + e*ry + f
typedef struct { float a, b, c, d, e, f; } cal_t;
static cal_t cal;
static bool calibrated, off;

static int read12(uint8_t cmd)
{
    uint8_t tx[3] = {cmd, 0, 0}, rx[3] = {0};
    spi_transaction_t t = {.length = 24, .tx_buffer = tx, .rx_buffer = rx};
    if (spi_device_transmit(dev, &t) != ESP_OK) return 0;
    return ((rx[1] << 8) | rx[2]) >> 3;
}

static void load(void)
{
    nvs_handle_t h;
    if (nvs_open("touch", NVS_READONLY, &h) != ESP_OK) return;
    size_t len = sizeof(cal);
    calibrated = nvs_get_blob(h, "cal", &cal, &len) == ESP_OK && len == sizeof(cal);
    uint8_t o = 0;
    nvs_get_u8(h, "off", &o);
    off = o;
    nvs_close(h);
}

static void save(void)
{
    nvs_handle_t h;
    if (nvs_open("touch", NVS_READWRITE, &h) != ESP_OK) return;
    if (calibrated) nvs_set_blob(h, "cal", &cal, sizeof(cal));
    nvs_set_u8(h, "off", off);
    nvs_commit(h);
    nvs_close(h);
}

bool touch_init(void)
{
    spi_device_interface_config_t dc = {
        .clock_speed_hz = 1000000, .mode = 0, .spics_io_num = PIN_TOUCH_CS, .queue_size = 1,
    };
    ok = spi_bus_add_device(SPI2_HOST, &dc, &dev) == ESP_OK;
    load();
    if (ok && calibrated) topbar_nav_setup(EV_STOP, true);   // the phone buttons (Settings) work with touch
    return ok;
}

bool touch_calibrated(void) { return calibrated; }
bool touch_is_off(void) { return off; }
bool touch_enabled(void) { return ok && calibrated && !off; }
void touch_set_off(bool o) { off = o; save(); }

bool touch_raw(int *rx, int *ry)
{
    if (!ok) return false;
    return tc_sample(read12, rx, ry);   // the careful reading (common/touchcore.h)
}

static bool calc_point(int *x, int *y)
{
    if (devtest_touch(x, y)) return true;             // (the PC or the web page taps)
    if (!touch_enabled()) return false;
    int rx, ry;
    if (!touch_raw(&rx, &ry)) return false;
    int sx = (int)(cal.a * rx + cal.b * ry + cal.c);
    int sy = (int)(cal.d * rx + cal.e * ry + cal.f);
    *x = sx < 0 ? 0 : sx >= SCREEN_W ? SCREEN_W - 1 : sx;
    *y = sy < 0 ? 0 : sy >= SCREEN_H ? SCREEN_H - 1 : sy;
    tc_flip(x, y);
    return true;
}

// every reading of the screen goes through here: a tap on the phone buttons at the bottom (Settings) is
// back / home / recent apps, whichever way the program reads the touch screen
static bool read_point(int *x, int *y)
{
    static tc_tap_t nav;
    int tx, ty;
    bool down = calc_point(x, y);
    bool zone = down && topbar_nav_zone(*x, *y);
    if (tc_tap_feed(&nav, zone, *x, *y, &tx, &ty)) topbar_nav_tap(tx, ty);
    return down;
}

bool touch_read(int *x, int *y)
{
    if (!read_point(x, y)) return false;
    return !topbar_nav_zone(*x, *y);   // the phone buttons at the bottom (Settings) are not the app's
}

bool touch_tap(int *x, int *y)
{
    static tc_tap_t t;
    int px, py;
    bool down = read_point(&px, &py);
    if (!tc_tap_feed(&t, down, px, py, x, y)) return false;   // a tap = the middle of its readings
    if (topbar_nav_zone(*x, *y)) return false;                  // that was for the phone buttons
    return true;
}

// ------------------------------------------------------------------ setup screen

static void cross(int x, int y, uint16_t c)
{
    gfx_rect(x - 12, y - 1, 25, 3, c);
    gfx_rect(x - 1, y - 12, 3, 25, c);
    gfx_frame(x - 5, y - 5, 11, 11, 1, c);
}

// waits for a steady press, returns the averaged raw point. false = cancelled with a button
static bool wait_point(int *rx, int *ry)
{
    // wait until the screen is not touched
    int a, b, quiet = 0;
    while (quiet < 10)
    {
        quiet = touch_raw(&a, &b) ? 0 : quiet + 1;
        input_event_t ev = input_poll();
        if (ev == EV_STOP || ev == EV_EXIT) return false;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    long sx = 0, sy = 0;
    int n = 0;
    while (n < 25)
    {
        input_event_t ev = input_poll();
        if (ev == EV_STOP || ev == EV_EXIT) return false;
        if (touch_raw(&a, &b))
        {
            if (n > 5) { sx += a; sy += b; }   // skip the first readings (finger still landing)
            n++;
        }
        else n = 0, sx = sy = 0;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    *rx = sx / (n - 6);
    *ry = sy / (n - 6);
    return true;
}

static void setup_screen(int step, int total, const int *px, const int *py)
{
    gfx_clear(C_BG);
    gfx_text_center(SCREEN_W / 2, 84, "TOUCH SETUP", F_BOLD, C_ACCENT);
    gfx_text_center(SCREEN_W / 2, 106, "Tap the middle of the cross", F_NORMAL, C_WHITE);
    gfx_text_center(SCREEN_W / 2, 126, "and hold it a moment (a pen works best).", F_SMALL, C_MUTED);
    gfx_text_center(SCREEN_W / 2, 144, "B: no touch screen / cancel", F_SMALL, C_DIM);
    char s[8];
    snprintf(s, sizeof(s), "%d / %d", step + 1, total);
    gfx_text_center(SCREEN_W / 2, 164, s, F_BOLD_S, C_YELLOW);
    for (int i = 0; i < step; i++) cross(px[i], py[i], C_DIM);
    cross(px[step], py[step], C_YELLOW);
    lcd_flush();
}

// after the setup: draw dots with a finger to check it
static bool test_screen(void)
{
    gfx_clear(C_BG);
    gfx_text_center(SCREEN_W / 2, 6, "Draw with your finger to test!", F_BOLD_S, C_ACCENT);
    gfx_round_rect(40, 196, 110, 34, 8, C_GREEN);
    gfx_text_center(95, 205, "Good!", F_BOLD, C_SEL_TEXT);
    gfx_round_rect(170, 196, 110, 34, 8, C_RED);
    gfx_text_center(225, 205, "Again", F_BOLD, C_SEL_TEXT);
    lcd_flush();
    int64_t start = millis();
    while (1)
    {
        input_event_t ev = input_poll();
        if (ev == EV_SELECT) return true;
        if (ev == EV_STOP) return false;
        int x, y;
        if (touch_read(&x, &y))
        {
            if (y >= 192 && millis() - start > 500)
            {
                if (x >= 40 && x < 150) { SFX_SELECT(); return true; }
                if (x >= 170 && x < 280) { SFX_HIT(); return false; }
            }
            if (y > 20 && y < 190)
            {
                gfx_circle(x, y, 3, C_YELLOW);
                lcd_flush_rows(y - 4, y + 5);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(8));
    }
}

bool touch_setup(void)
{
    if (!ok) return false;
    while (1)
    {
        // 5 crosses: one near every corner and one in the middle (each a bit random, so it's different every time),
        // in a random order. More points = the small errors of every tap even out (a "best fit").
        enum { N = 5 };
        int px[N], py[N];
        px[0] = 18 + rnd(40);   py[0] = 18 + rnd(30);     // top left
        px[1] = 302 - rnd(40);  py[1] = 18 + rnd(30);     // top right
        px[2] = 18 + rnd(40);   py[2] = 222 - rnd(30);    // bottom left
        px[3] = 302 - rnd(40);  py[3] = 222 - rnd(30);    // bottom right
        px[4] = 130 + rnd(60);  py[4] = 40 + rnd(20);     // the middle (above the text)
        for (int i = N - 1; i > 0; i--)
        {
            int j = rnd(i + 1), t = px[i];
            px[i] = px[j]; px[j] = t;
            t = py[i]; py[i] = py[j]; py[j] = t;
        }
        int rx[N], ry[N];
        for (int i = 0; i < N; i++)
        {
            setup_screen(i, N, px, py);
            if (!wait_point(&rx[i], &ry[i])) return false;
            SFX_SELECT();
        }
        for (int i = 0; i < N; i++) tc_flip(&px[i], &py[i]);   // (saved for the picture that is not turned around)
        cal_t c;
        bool good = tc_fit(rx, ry, px, N, &c.a, &c.b, &c.c) && tc_fit(rx, ry, py, N, &c.d, &c.e, &c.f);
        // how far off is the fit at the crosses? (a wrong tap or bad wires = far off)
        int worst = 0;
        for (int i = 0; good && i < N; i++)
        {
            int ex = (int)(c.a * rx[i] + c.b * ry[i] + c.c) - px[i], ey = (int)(c.d * rx[i] + c.e * ry[i] + c.f) - py[i];
            int e = abs(ex) > abs(ey) ? abs(ex) : abs(ey);
            if (e > worst) worst = e;
        }
        if (!good || worst > 25)
        {
            gfx_clear(C_BG);
            gfx_text_center(SCREEN_W / 2, 92, good ? "One tap was off. Let's try again!" : "Hmm, that didn't work.", F_BOLD, C_RED);
            gfx_text_center(SCREEN_W / 2, 118, good ? "Tap right in the middle of each cross." : "Check the touch wires (T_CLK, T_DO, T_DIN, T_CS).", F_SMALL, C_MUTED);
            lcd_flush();
            SFX_HIT();
            vTaskDelay(pdMS_TO_TICKS(2500));
            if (!good) return false;
            continue;
        }
        cal_t old = cal;
        bool was = calibrated, was_off = off;
        cal = c;
        calibrated = true;
        off = false;
        if (test_screen()) { save(); topbar_nav_setup(EV_STOP, true); return true; }
        cal = old; calibrated = was; off = was_off;
    }
}
