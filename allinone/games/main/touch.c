// XPT2046 resistive touch screen.
// Wiring: T_CS = GPIO16, T_CLK = GPIO12, T_DIN = GPIO11, T_DO = GPIO13 (same wires as the screen),
// T_IRQ = GPIO17 (not needed: we measure the pressure instead).
#include "touch.h"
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
    if (spi_device_polling_transmit(dev, &t) != ESP_OK) return 0;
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
    return ok;
}

bool touch_calibrated(void) { return calibrated; }
bool touch_is_off(void) { return off; }
bool touch_enabled(void) { return ok && calibrated && !off; }
void touch_set_off(bool o) { off = o; save(); }

static int cmp_int(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }

bool touch_raw(int *rx, int *ry)
{
    if (!ok) return false;
    // pressure: a real touch gives a middle value. A missing chip or a broken wire gives 0 or 4095.
    int z1 = read12(0xB0);
    int z2 = read12(0xC0);
    if (z1 < 90 || z1 > 4000 || z2 < z1) { read12(0x90); return false; }
    int xs[5], ys[5];
    for (int i = 0; i < 5; i++) { xs[i] = read12(0xD0); ys[i] = read12(0x90); }
    // check the pressure again (lifting the finger gives wild values)
    z1 = read12(0xB0);
    read12(0x90 + 0);   // ends with power-down so the pen interrupt stays on
    if (z1 < 90 || z1 > 4000) return false;
    qsort(xs, 5, sizeof(int), cmp_int);
    qsort(ys, 5, sizeof(int), cmp_int);
    if (xs[3] - xs[1] > 120 || ys[3] - ys[1] > 120) return false;   // noisy: ignore
    if (xs[2] < 30 || xs[2] > 4070 || ys[2] < 30 || ys[2] > 4070) return false;
    *rx = xs[2];
    *ry = ys[2];
    return true;
}

bool touch_read(int *x, int *y)
{
    if (!touch_enabled()) return false;
    int rx, ry;
    if (!touch_raw(&rx, &ry)) return false;
    int sx = (int)(cal.a * rx + cal.b * ry + cal.c);
    int sy = (int)(cal.d * rx + cal.e * ry + cal.f);
    *x = sx < 0 ? 0 : sx >= SCREEN_W ? SCREEN_W - 1 : sx;
    *y = sy < 0 ? 0 : sy >= SCREEN_H ? SCREEN_H - 1 : sy;
    return true;
}

bool touch_tap(int *x, int *y)
{
    static bool down;
    static int lx, ly, count;
    int tx, ty;
    if (touch_read(&tx, &ty))
    {
        if (!down) count = 0;
        down = true;
        lx = tx; ly = ty; count++;
        return false;
    }
    if (down)
    {
        down = false;
        if (count >= 2) { *x = lx; *y = ly; return true; }   // 2+ readings = a real tap
    }
    return false;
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

static void setup_screen(int step, const int *px, const int *py)
{
    gfx_clear(C_BG);
    gfx_text_center(SCREEN_W / 2, 92, "TOUCH SETUP", F_BOLD, C_ACCENT);
    gfx_text_center(SCREEN_W / 2, 114, "Tap the middle of the cross", F_NORMAL, C_WHITE);
    gfx_text_center(SCREEN_W / 2, 134, "and hold it a moment (a pen works best).", F_SMALL, C_MUTED);
    gfx_text_center(SCREEN_W / 2, 152, "C: no touch screen / cancel", F_SMALL, C_DIM);
    char s[8];
    snprintf(s, sizeof(s), "%d / 3", step + 1);
    gfx_text_center(SCREEN_W / 2, 172, s, F_BOLD_S, C_YELLOW);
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
        // 3 crosses in random spots (different every time), still far apart: one near a corner,
        // one on the other side and one at the far edge, so the setup stays accurate
        int px[3], py[3];
        bool right = rnd(2), bottom = rnd(2);
        px[0] = right ? 300 - rnd(70) : 20 + rnd(70);          // a corner
        py[0] = bottom ? 220 - rnd(40) : 20 + rnd(40);
        px[1] = right ? 20 + rnd(25) : 300 - rnd(25);          // the other side, middle height (outside the text)
        py[1] = 95 + rnd(50);
        px[2] = 110 + rnd(100);                                // the far edge, around the middle
        py[2] = bottom ? 20 + rnd(30) : 220 - rnd(30);
        for (int i = 2; i > 0; i--)                            // and in a random order
        {
            int j = rnd(i + 1), t = px[i];
            px[i] = px[j]; px[j] = t;
            t = py[i]; py[i] = py[j]; py[j] = t;
        }
        int rx[3], ry[3];
        for (int i = 0; i < 3; i++)
        {
            setup_screen(i, px, py);
            if (!wait_point(&rx[i], &ry[i])) return false;
            SFX_SELECT();
        }
        // solve the two 3x3 systems [rx ry 1] * (a b c) = px
        float m[3][3], det;
        for (int i = 0; i < 3; i++) { m[i][0] = rx[i]; m[i][1] = ry[i]; m[i][2] = 1; }
        det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
              m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
        if (det > -1000 && det < 1000)   // the points were (almost) the same: the wiring isn't right
        {
            gfx_clear(C_BG);
            gfx_text_center(SCREEN_W / 2, 100, "Hmm, that didn't work.", F_BOLD, C_RED);
            gfx_text_center(SCREEN_W / 2, 124, "Check the touch wires (T_CLK, T_DO, T_DIN, T_CS).", F_SMALL, C_MUTED);
            lcd_flush();
            SFX_HIT();
            vTaskDelay(pdMS_TO_TICKS(2500));
            return false;
        }
        float inv[3][3];
        inv[0][0] = (m[1][1] * m[2][2] - m[1][2] * m[2][1]) / det;
        inv[0][1] = (m[0][2] * m[2][1] - m[0][1] * m[2][2]) / det;
        inv[0][2] = (m[0][1] * m[1][2] - m[0][2] * m[1][1]) / det;
        inv[1][0] = (m[1][2] * m[2][0] - m[1][0] * m[2][2]) / det;
        inv[1][1] = (m[0][0] * m[2][2] - m[0][2] * m[2][0]) / det;
        inv[1][2] = (m[0][2] * m[1][0] - m[0][0] * m[1][2]) / det;
        inv[2][0] = (m[1][0] * m[2][1] - m[1][1] * m[2][0]) / det;
        inv[2][1] = (m[0][1] * m[2][0] - m[0][0] * m[2][1]) / det;
        inv[2][2] = (m[0][0] * m[1][1] - m[0][1] * m[1][0]) / det;
        cal_t c;
        c.a = inv[0][0] * px[0] + inv[0][1] * px[1] + inv[0][2] * px[2];
        c.b = inv[1][0] * px[0] + inv[1][1] * px[1] + inv[1][2] * px[2];
        c.c = inv[2][0] * px[0] + inv[2][1] * px[1] + inv[2][2] * px[2];
        c.d = inv[0][0] * py[0] + inv[0][1] * py[1] + inv[0][2] * py[2];
        c.e = inv[1][0] * py[0] + inv[1][1] * py[1] + inv[1][2] * py[2];
        c.f = inv[2][0] * py[0] + inv[2][1] * py[1] + inv[2][2] * py[2];
        cal_t old = cal;
        bool was = calibrated, was_off = off;
        cal = c;
        calibrated = true;
        off = false;
        if (test_screen()) { save(); return true; }
        cal = old; calibrated = was; off = was_off;
    }
}
