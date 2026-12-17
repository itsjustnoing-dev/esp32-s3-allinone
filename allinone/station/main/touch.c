// XPT2046 touch screen for the Station programs (the same driver as the home screen) + gestures.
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
#include "esp_timer.h"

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
    if (ok && calibrated) topbar_nav_setup(EV_STOP, true);   // the phone buttons (Settings) work here too
    return ok;
}

static bool touch_enabled(void) { return ok && calibrated && !off; }
bool touch_ready(void) { return touch_enabled(); }
void touch_reload(void) { load(); }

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
    *x = sx; *y = sy;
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

// What the finger does, as events:
//   a tap            EV_TAP, where: tap_x, tap_y
//   sliding up/down  EV_DOWN / EV_UP, one for every row the finger passes (a list follows the finger)
//   a swipe          EV_RIGHT (finger to the left: next page) or EV_LEFT
int tap_x, tap_y;
input_event_t touch_gesture(void)
{
    static tc_tap_t t;
    static bool was, moved, swiped;
    static int x0, y0, last_y;
    static int64_t next;
    int64_t now = esp_timer_get_time();
    if (now < next) return EV_NONE;                  // (reading the chip 60 times a second is enough)
    next = now + 16000;
    int x = 0, y = 0, tx, ty;
    bool down = read_point(&x, &y) && !topbar_nav_zone(x, y);
    bool tap = tc_tap_feed(&t, down, x, y, &tx, &ty);
    if (down && !was) { x0 = x; y0 = last_y = y; moved = swiped = false; }
    was = down;
    if (tap && !moved)
    {
        tap_x = tx; tap_y = ty;
        return EV_TAP;
    }
    if (!down || swiped) return EV_NONE;
    int dx = x - x0, dy = y - y0;
    if (abs(dx) > 50 && abs(dx) > abs(dy) * 3 / 2) { moved = swiped = true; return dx < 0 ? EV_RIGHT : EV_LEFT; }
    if (abs(dy) > 14 && abs(dy) > abs(dx)) moved = true;
    if (moved && abs(y - last_y) >= 24)
    {
        int up = y < last_y;
        last_y += up ? -24 : 24;
        return up ? EV_DOWN : EV_UP;
    }
    return EV_NONE;
}

void tap_clear(void) { tap_x = tap_y = -1; }
