// XPT2046 touch screen (copy of the Games driver, without the setup screen).
// Wiring: T_CS = GPIO16, T_CLK = GPIO12, T_DIN = GPIO11, T_DO = GPIO13.
#include "touch.h"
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


bool touch_init(void)
{
    spi_device_interface_config_t dc = {
        .clock_speed_hz = 1000000, .mode = 0, .spics_io_num = PIN_TOUCH_CS, .queue_size = 1,
    };
    ok = spi_bus_add_device(SPI2_HOST, &dc, &dev) == ESP_OK;
    load();
    return ok;
}

static bool touch_enabled(void) { return ok && calibrated && !off; }
bool touch_ready(void) { return touch_enabled(); }
void touch_reload(void) { load(); }

static int cmp_int(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }

static bool touch_raw(int *rx, int *ry)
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
    sx = sx < 0 ? 0 : sx >= SCREEN_W ? SCREEN_W - 1 : sx;
    sy = sy < 0 ? 0 : sy >= SCREEN_H ? SCREEN_H - 1 : sy;
    // the screen standing tall: turn the point the same way as the picture
    int r = lcd_rotation();
    if (r == 1) { *x = SCREEN_H - 1 - sy; *y = sx; }
    else if (r == 2) { *x = sy; *y = SCREEN_W - 1 - sx; }
    else { *x = sx; *y = sy; }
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


// Pin check: ask the touch chip for its temperature sensor. A real chip answers about 500..1500 every time;
// no chip / a loose MISO or CS wire gives 0, 4095 or random numbers. Returns the middle reading, -1 = no answer.
int touch_chip_check(void)
{
    if (!ok) return -1;
    int v[5];
    for (int i = 0; i < 5; i++) v[i] = read12(0x84);   // TEMP0, single ended
    read12(0x90);                                      // back to power-down (pen interrupt on)
    qsort(v, 5, sizeof(int), cmp_int);
    if (v[4] - v[0] > 150 || v[2] < 150 || v[2] > 2500) return -1;
    return v[2];
}
