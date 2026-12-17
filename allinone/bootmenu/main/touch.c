// XPT2046 touch screen (copy of the Games driver, without the setup screen).
// Wiring: T_CS = GPIO16, T_CLK = GPIO12, T_DIN = GPIO11, T_DO = GPIO13.
#include "touch.h"
#include "touchcore.h"
#include "devtest.h"
#include "input.h"
#include "topbar.h"
#include "lcd.h"
#include "board.h"
#include <string.h>
#include <stdlib.h>
#include "driver/spi_master.h"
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

static bool touch_enabled(void) { return ok && calibrated && !off; }
bool touch_ready(void) { return touch_enabled(); }
void touch_reload(void) { load(); }

// a finger on a screen that was never set up: then the home screen opens the touch setup
bool touch_wants_setup(void)
{
    static int n;
    if (!ok || calibrated || off) return false;
    int rx, ry;
    n = tc_sample(read12, &rx, &ry) ? n + 1 : 0;
    return n >= 6;
}

static bool touch_raw(int *rx, int *ry)
{
    if (!ok) return false;
    return tc_sample(read12, rx, ry);   // the careful reading (common/touchcore.h)
}

static bool calc_point(int *x, int *y)
{
    if (devtest_touch(x, y)) return true;             // (the PC taps: test mode)
    if (!touch_enabled()) return false;
    int rx, ry;
    if (!touch_raw(&rx, &ry)) return false;
    int sx = (int)(cal.a * rx + cal.b * ry + cal.c);
    int sy = (int)(cal.d * rx + cal.e * ry + cal.f);
    sx = sx < 0 ? 0 : sx >= SCREEN_W ? SCREEN_W - 1 : sx;
    sy = sy < 0 ? 0 : sy >= SCREEN_H ? SCREEN_H - 1 : sy;
    tc_flip(&sx, &sy);
    // the screen standing tall: turn the point the same way as the picture
    int r = lcd_rotation();
    if (r == 1) { *x = SCREEN_H - 1 - sy; *y = sx; }
    else if (r == 2) { *x = sy; *y = SCREEN_W - 1 - sx; }
    else { *x = sx; *y = sy; }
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


// Pin check: ask the touch chip for its temperature sensor. A real chip answers about 500..1500 every time;
// no chip / a loose MISO or CS wire gives 0, 4095 or random numbers. Returns the middle reading, -1 = no answer.
int touch_chip_check(void)
{
    if (!ok) return -1;
    int v[5];
    for (int i = 0; i < 5; i++) v[i] = read12(0x84);   // TEMP0, single ended
    read12(0x90);                                      // back to power-down (pen interrupt on)
    qsort(v, 5, sizeof(int), tc_cmp);
    if (v[4] - v[0] > 150 || v[2] < 150 || v[2] > 2500) return -1;
    return v[2];
}
