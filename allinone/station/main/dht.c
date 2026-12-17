// DHT11 temperature + humidity sensor on one data wire (PIN_DHT).
// The ESP pulls the line low for 20 ms ("wake up"), then the sensor answers with 40 bits:
// every bit is a short low pulse followed by a high pulse - short high (~26 us) = 0, long high (~70 us) = 1.
#include "sdkconfig.h"
#if CONFIG_IDF_TARGET_ESP32P4   // this board has no DHT11 (its pin is a keypad wire now): the weather comes from the internet
#include <stdbool.h>
void dht_start(void) {}
bool dht_get(float *t, float *h) { (void)t; (void)h; return false; }
bool dht_missing(void) { return true; }
#else
#include "station.h"
#include "syscfg.h"
#include "driver/gpio.h"
#include "esp_timer.h"
#include "esp_rom_sys.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "dht";
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static volatile float t_c, h_pct;
static volatile bool have;
static volatile int fails;

// waits while the line is at `level`; returns how long that took in us, or -1 on timeout
static int IRAM_ATTR wait_while(int level, int timeout_us)
{
    int64_t start = esp_timer_get_time();
    while (gpio_get_level(PIN_DHT) == level)
        if (esp_timer_get_time() - start > timeout_us) return -1;
    return (int)(esp_timer_get_time() - start);
}

static bool dht_read(float *t, float *h)
{
    uint8_t d[5] = {0};
    gpio_set_level(PIN_DHT, 0);          // wake the sensor up
    vTaskDelay(pdMS_TO_TICKS(20));
    bool ok = true;
    portENTER_CRITICAL(&mux);            // the bits are only microseconds long: no interruptions now
    gpio_set_level(PIN_DHT, 1);          // let go of the line (pull-up makes it high)
    esp_rom_delay_us(25);
    ok = wait_while(1, 100) >= 0 && wait_while(0, 120) >= 0 && wait_while(1, 120) >= 0;   // sensor: "I'm here"
    for (int i = 0; ok && i < 40; i++)
    {
        if (wait_while(0, 90) < 0) { ok = false; break; }
        int high = wait_while(1, 110);
        if (high < 0) { ok = false; break; }
        d[i / 8] = (d[i / 8] << 1) | (high > 45 ? 1 : 0);
    }
    portEXIT_CRITICAL(&mux);
    gpio_set_level(PIN_DHT, 1);
    if (!ok) return false;
    if ((uint8_t)(d[0] + d[1] + d[2] + d[3]) != d[4]) return false;   // checksum
    if (d[0] == 0 && d[2] == 0) return false;                        // all zero = nothing there
    *h = d[0] + d[1] * 0.1f;
    *t = d[2] + (d[3] & 0x7F) * 0.1f;
    if (d[3] & 0x80) *t = -*t;   // below zero (newer DHT11s)
    return *h <= 100;
}

static void dht_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(1500));     // the sensor needs a second after power-on
    while (1)
    {
        float t, h;
        bool ok = false;
        for (int attempt = 0; attempt < 2 && !ok; attempt++)
        {
            ok = dht_read(&t, &h);
            if (!ok) vTaskDelay(pdMS_TO_TICKS(1200));
        }
        if (ok)
        {
            // smooth a little so the number doesn't jump around
            if (have) { t_c = t_c * 0.5f + t * 0.5f; h_pct = h_pct * 0.5f + h * 0.5f; }
            else { t_c = t; h_pct = h; }
            have = true;
            fails = 0;
        }
        else if (++fails == 3)
            ESP_LOGW(TAG, "No answer from the DHT11 on GPIO%d", PIN_DHT);
        vTaskDelay(pdMS_TO_TICKS(2500));
    }
}

void dht_start(void)
{
    static bool started;
    if (started || !sys_on(SYS_DHT)) return;   // (running already / switched off in Settings)
    started = true;
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << PIN_DHT,
        .mode = GPIO_MODE_INPUT_OUTPUT_OD,   // open drain: we only ever pull low or let go
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&io);
    gpio_set_level(PIN_DHT, 1);
    // core 1: the WiFi runs on core 0, so the short "no interruptions" moments don't bother it
    xTaskCreatePinnedToCore(dht_task, "dht", 3072, NULL, 3, NULL, 1);
}

bool dht_get(float *temp_c, float *hum)
{
    if (!have || fails >= 5) return false;   // a reading from long ago is not shown
    *temp_c = t_c;
    *hum = h_pct;
    return true;
}

bool dht_missing(void) { return fails >= 3; }
#endif
