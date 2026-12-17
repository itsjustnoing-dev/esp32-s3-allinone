// The WiFi sign of every program (see wlan.h).
#include "wlan.h"
#include "gfx.h"
#include "esp_timer.h"

int wifi_bars_of(int rssi) { return rssi > -58 ? 4 : rssi > -68 ? 3 : rssi > -78 ? 2 : 1; }

void wifi_icon(int x, int y, int level, bool busy, uint16_t on, uint16_t off)
{
    if (busy) level = (int)(esp_timer_get_time() / 250000) % 5;
    for (int i = 0; i < 4; i++)
    {
        int h = 5 + i * 3;
        gfx_round_rect(x + i * 5, y + 15 - h, 4, h, 1, i < level ? on : off);
    }
    if (!busy && level <= 0) gfx_line(x + 1, y + 1, x + 18, y + 14, 2.4f, HEX(0xFF4D4D));
}
