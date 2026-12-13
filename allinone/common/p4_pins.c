// Is there a wire in a pin? A pin with a wire takes longer to charge through the weak pull resistor inside the chip
// (a wire holds more electricity than a bare pin): about 450 ns bare, 900 ns with a wire. Used to find the screen's CS.
#include "sdkconfig.h"
#if CONFIG_IDF_TARGET_ESP32P4
#include <stdlib.h>
#include "board_p4.h"
#include "esp_rom_sys.h"
#include "esp_cpu.h"
#include "esp_log.h"
#include "driver/dedic_gpio.h"
#include "hal/dedic_gpio_cpu_ll.h"
#include "hal/gpio_ll.h"
#include "soc/gpio_struct.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static int cmp(const void *a, const void *b) { uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b; return x < y ? -1 : x > y; }

static int charge_ns(int pin, bool up)
{
    gpio_config_t c = {.pin_bit_mask = 1ULL << pin, .mode = GPIO_MODE_INPUT_OUTPUT, .pull_up_en = up, .pull_down_en = !up};
    gpio_config(&c);
    int arr[1] = {pin};
    dedic_gpio_bundle_handle_t b = NULL;
    dedic_gpio_bundle_config_t bc = {.gpio_array = arr, .array_size = 1, .flags = {.in_en = 1}};
    uint32_t mask = 0, t[9];
    if (dedic_gpio_new_bundle(&bc, &b) != ESP_OK) return 0;
    dedic_gpio_get_in_mask(b, &mask);
    uint32_t want = up ? mask : 0;
    for (int r = 0; r < 9; r++)
    {
        gpio_ll_set_level(&GPIO, pin, !up);
        gpio_ll_output_enable(&GPIO, pin);
        esp_rom_delay_us(30);
        portENTER_CRITICAL(&mux);
        uint32_t t0 = esp_cpu_get_cycle_count(), dt;
        gpio_ll_output_disable(&GPIO, pin);
        do dt = esp_cpu_get_cycle_count() - t0;
        while ((dedic_gpio_cpu_ll_read_in() & mask) != want && dt < 12000);
        portEXIT_CRITICAL(&mux);
        t[r] = dt;
    }
    gpio_ll_output_disable(&GPIO, pin);
    dedic_gpio_del_bundle(b);
    gpio_reset_pin(pin);
    qsort(t, 9, sizeof(t[0]), cmp);
    return t[4] * 1000 / CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ;
}

gpio_num_t p4_cs_pin(void)
{
    static int cs;
    if (cs) return cs;
    int a = (charge_ns(24, true) + charge_ns(24, false)) / 2, b = (charge_ns(22, true) + charge_ns(22, false)) / 2;
    bool w24 = a > 620, w22 = b > 700;
    cs = w22 && !w24 ? 22 : 24;
    ESP_LOGI("pins", "screen CS is on GPIO%d (GPIO24: %s, GPIO22: %s; %d / %d ns)", cs, w24 ? "wire" : "empty", w22 ? "wire" : "empty", a, b);
    return cs;
}

gpio_num_t p4_a_pin(void) { return p4_cs_pin() == 24 ? 22 : 24; }
#endif
