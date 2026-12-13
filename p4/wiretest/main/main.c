// Wire test for the ESP32-P4-NANO. Everything is printed over USB:
//   1. every header pin: bare, or is something attached?
//   2. ask the ILI9341 and the XPT2046 for an answer on the pins they should be on
//   3. no answer: try every order of the 7 screen/touch pins, to find swapped wires
//   4. paint the screen red / green / blue, over and over
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_rom_sys.h"
#include "esp_cpu.h"
#include "driver/dedic_gpio.h"
#include "hal/dedic_gpio_cpu_ll.h"
#include "hal/gpio_ll.h"
#include "soc/gpio_struct.h"
#include "esp_ldo_regulator.h"
#include "board_p4.h"
#include "link_proto.h"
#include "driver/uart.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_rom_crc.h"
#include "esp_timer.h"
#include "esp_ota_ops.h"

typedef struct { int sck, mosi, miso, cs, dc, rst, tcs; } pins_t;
static int half_us = 1;

static void out(int p, int v)
{
    gpio_set_level(p, v);
    gpio_set_direction(p, GPIO_MODE_INPUT_OUTPUT);
    gpio_set_drive_capability(p, GPIO_DRIVE_CAP_1);
}
static void in(int p, int up, int down)
{
    gpio_config_t c = {.pin_bit_mask = 1ULL << p, .mode = GPIO_MODE_INPUT, .pull_up_en = up, .pull_down_en = down};
    gpio_config(&c);
}
static void setup(const pins_t *w)
{
    out(w->cs, 1); out(w->tcs, 1); out(w->rst, 1); out(w->dc, 1); out(w->sck, 0); out(w->mosi, 0); in(w->miso, 0, 1);
}
static void wr(const pins_t *w, int v)
{
    for (int i = 7; i >= 0; i--)
    {
        gpio_set_level(w->mosi, v >> i & 1); esp_rom_delay_us(half_us);
        gpio_set_level(w->sck, 1); esp_rom_delay_us(half_us);
        gpio_set_level(w->sck, 0);
    }
}
static int rd(const pins_t *w)
{
    int v = 0;
    for (int i = 0; i < 8; i++)
    {
        esp_rom_delay_us(half_us); gpio_set_level(w->sck, 1);
        v = v << 1 | gpio_get_level(w->miso);
        esp_rom_delay_us(half_us); gpio_set_level(w->sck, 0);
    }
    return v;
}
static void readreg(const pins_t *w, int c, uint8_t *b, int n)
{
    gpio_set_level(w->cs, 0); gpio_set_level(w->dc, 0); wr(w, c); gpio_set_level(w->dc, 1);
    for (int i = 0; i < n; i++) b[i] = rd(w);
    gpio_set_level(w->cs, 1);
}
static void cmd(const pins_t *w, int c, const uint8_t *d, int n)
{
    gpio_set_level(w->cs, 0); gpio_set_level(w->dc, 0); wr(w, c); gpio_set_level(w->dc, 1);
    for (int i = 0; i < n; i++) wr(w, d[i]);
    gpio_set_level(w->cs, 1);
}
static bool is_lcd(const uint8_t *b) { return b[2] == 0x93 && b[3] == 0x41; }
static int touch_read(const pins_t *w, int c)
{
    gpio_set_level(w->tcs, 0); wr(w, c); int v = rd(w) << 8; v |= rd(w); gpio_set_level(w->tcs, 1);
    return v >> 3 & 0xFFF;
}

static portMUX_TYPE pin_mux = portMUX_INITIALIZER_UNLOCKED;
static int cmp_u32(const void *a, const void *b) { uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b; return x < y ? -1 : x > y; }
static int charge_ns(int pin, bool up)
{
    gpio_config_t c = {.pin_bit_mask = 1ULL << pin, .mode = GPIO_MODE_INPUT_OUTPUT, .pull_up_en = up, .pull_down_en = !up};
    gpio_config(&c);
    int arr[1] = {pin};
    dedic_gpio_bundle_handle_t b = NULL;
    dedic_gpio_bundle_config_t bc = {.gpio_array = arr, .array_size = 1, .flags = {.in_en = 1}};
    uint32_t mask = 0;
    if (dedic_gpio_new_bundle(&bc, &b) != ESP_OK) return -1;
    dedic_gpio_get_in_mask(b, &mask);
    uint32_t want = up ? mask : 0;
    uint32_t t[9];
    for (int r = 0; r < 9; r++)
    {
        gpio_ll_set_level(&GPIO, pin, !up);
        gpio_ll_output_enable(&GPIO, pin);
        esp_rom_delay_us(30);
        portENTER_CRITICAL(&pin_mux);
        uint32_t t0 = esp_cpu_get_cycle_count(), dt;
        gpio_ll_output_disable(&GPIO, pin);
        do dt = esp_cpu_get_cycle_count() - t0;
        while ((dedic_gpio_cpu_ll_read_in() & mask) != want && dt < 48000);
        portEXIT_CRITICAL(&pin_mux);
        t[r] = dt;
    }
    gpio_ll_output_disable(&GPIO, pin);
    dedic_gpio_del_bundle(b);
    qsort(t, 9, sizeof(t[0]), cmp_u32);
    return t[4] * 1000 / CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ;
}

static const struct { int p; const char *n; } H[] = {
    {5, "SCK + T_CLK"}, {4, "MOSI + T_DIN"}, {23, "MISO + T_DO"}, {24, "screen CS"}, {32, "screen DC"}, {33, "screen RESET"},
    {27, "T_CS"}, {20, "VRx"}, {21, "VRy"}, {26, "SW"}, {22, "button A"}, {25, "button B"}, {46, "button C"},
    {47, "button MENU"}, {48, "button MODE"}, {36, "DHT11"}, {2, "camera GPIO21"}, {3, "camera GPIO47"}};

static bool swap_search(pins_t *found)
{
    const int P[7] = {5, 4, 23, PIN_LCD_CS, 32, 33, 27};
    int tries = 0;
    for (int rst = 0; rst < 7; rst++) for (int cs = 0; cs < 7; cs++) for (int dc = 0; dc < 7; dc++)
    for (int s = 0; s < 7; s++) for (int mo = 0; mo < 7; mo++) for (int mi = 0; mi < 7; mi++)
    {
        int m = 1 << rst | 1 << cs | 1 << dc | 1 << s | 1 << mo | 1 << mi;
        if (__builtin_popcount(m) != 6) continue;
        int t = __builtin_ctz(~m & 127);
        pins_t w = {P[s], P[mo], P[mi], P[cs], P[dc], P[rst], P[t]};
        setup(&w);
        vTaskDelay(pdMS_TO_TICKS(8));
        uint8_t b[4];
        readreg(&w, 0xD3, b, 4);
        tries++;
        if (is_lcd(b)) { *found = w; printf("WT: found after %d tries\n", tries); return true; }
    }
    printf("WT: no order of the 7 wires gives an answer (%d tries)\n", tries);
    return false;
}

static void paint(const pins_t *w)
{
    static const uint16_t C[] = {0xF800, 0x07E0, 0x001F, 0xFFFF};
    static int k;
    half_us = 0;
    gpio_set_level(w->rst, 0); vTaskDelay(20); gpio_set_level(w->rst, 1); vTaskDelay(130);
    cmd(w, 0x3A, (uint8_t[]){0x55}, 1);
    cmd(w, 0x36, (uint8_t[]){0x68}, 1);
    cmd(w, 0x11, NULL, 0); vTaskDelay(130);
    cmd(w, 0x29, NULL, 0);
    cmd(w, 0x2A, (uint8_t[]){0, 0, 1, 63}, 4);
    cmd(w, 0x2B, (uint8_t[]){0, 0, 0, 239}, 4);
    gpio_set_level(w->cs, 0); gpio_set_level(w->dc, 0); wr(w, 0x2C); gpio_set_level(w->dc, 1);
    for (int i = 0; i < 320 * 240; i++) { wr(w, C[k] >> 8); wr(w, C[k] & 255); }
    gpio_set_level(w->cs, 1);
    half_us = 1;
    cmd(w, 0x2A, (uint8_t[]){0, 100, 0, 101}, 4);
    cmd(w, 0x2B, (uint8_t[]){0, 100, 0, 101}, 4);
    uint8_t b[4], s[5];
    readreg(w, 0x2E, b, 4);
    readreg(w, 0x09, s, 5);
    if (0) printf("WT: painted %04x, read back %02x %02x %02x %02x, status %02x %02x %02x %02x %02x\n", C[k], b[0], b[1], b[2], b[3], s[0], s[1], s[2], s[3], s[4]);
    k = (k + 1) % 4;
}


// the camera board: send a "hello" and see if it answers
static bool cam_ping(int tx, int rx, lk_info_t *info)
{
    uart_config_t uc = {.baud_rate = CAM_BAUD, .data_bits = UART_DATA_8_BITS, .parity = UART_PARITY_DISABLE, .stop_bits = UART_STOP_BITS_1,
                        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE, .source_clk = UART_SCLK_DEFAULT};
    uart_driver_install(UART_NUM_1, 1024, 0, 0, NULL, 0);
    uart_param_config(UART_NUM_1, &uc);
    uart_set_pin(UART_NUM_1, tx, rx, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    gpio_set_pull_mode(rx, GPIO_PULLUP_ONLY);
    vTaskDelay(5);
    bool ok = false;
    for (int n = 0; n < 3 && !ok; n++)
    {
        uart_flush_input(UART_NUM_1);
        lk_hdr_t h = {.magic = LK_MAGIC_REQ, .cmd = LK_PING, .seq = 77 + n};
        h.crc = esp_rom_crc32_le(0, (uint8_t *)&h, LK_HDR);
        uart_write_bytes(UART_NUM_1, &h, LK_HDR);
        uint8_t b[LK_HDR + sizeof(lk_info_t)];
        int got = uart_read_bytes(UART_NUM_1, b, sizeof(b), pdMS_TO_TICKS(60));
        lk_hdr_t *r = (lk_hdr_t *)b;
        ok = got == sizeof(b) && r->magic == LK_MAGIC_RESP;
        if (ok) memcpy(info, b + LK_HDR, sizeof(*info));
    }
    uart_driver_delete(UART_NUM_1);
    gpio_reset_pin(tx); gpio_reset_pin(rx);
    return ok;
}

// the DHT11: 18 ms low, then it answers with 40 bits
static bool dht(int *t, int *h)
{
    int p = PIN_DHT; uint8_t b[5] = {0};
    gpio_config_t c = {.pin_bit_mask = 1ULL << p, .mode = GPIO_MODE_INPUT_OUTPUT_OD, .pull_up_en = 1};
    gpio_config(&c);
    gpio_set_level(p, 0); vTaskDelay(pdMS_TO_TICKS(20));
    bool ok = true;
    portENTER_CRITICAL(&pin_mux);
    gpio_set_level(p, 1);
#define WAITL(v, us) ({ int64_t a = esp_timer_get_time(); while (gpio_get_level(p) != (v) && esp_timer_get_time() - a < (us)) ; gpio_get_level(p) == (v); })
    esp_rom_delay_us(5);
    ok = WAITL(0, 100) && WAITL(1, 120) && WAITL(0, 120);
    for (int i = 0; ok && i < 40; i++)
    {
        ok = WAITL(1, 90);
        int64_t a = esp_timer_get_time();
        ok = ok && WAITL(0, 110);
        b[i / 8] = b[i / 8] << 1 | (esp_timer_get_time() - a > 45);
    }
    portEXIT_CRITICAL(&pin_mux);
    *h = b[0]; *t = b[2];
    return ok && b[4] == (uint8_t)(b[0] + b[1] + b[2] + b[3]);
}

void app_main(void)
{
    // the next restart goes back to the home screen
    const esp_partition_t *home = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, NULL);
    if (home) esp_ota_set_boot_partition(home);
    esp_ldo_channel_handle_t l;
    esp_ldo_channel_config_t lc = {.chan_id = 4, .voltage_mv = 3300};
    esp_ldo_acquire_channel(&lc, &l);
    vTaskDelay(pdMS_TO_TICKS(50));
    static const int X[] = {0, 1, 6, 7, 8, 54};       // pins that should stay free: is a wire stuck in one of them?
    for (int i = 0; i < 6; i++)
    {
        in(X[i], 1, 0); esp_rom_delay_us(3000); int u = gpio_get_level(X[i]);
        in(X[i], 0, 1); esp_rom_delay_us(3000); int d = gpio_get_level(X[i]);
        printf("WT: free pin GPIO%d: up %d down %d, %d / %d ns\n", X[i], u, d, charge_ns(X[i], true), charge_ns(X[i], false));
        gpio_reset_pin(X[i]);
    }
    adc_oneshot_unit_handle_t adc;
    adc_oneshot_unit_init_cfg_t ac = {.unit_id = ADC_UNIT_1};
    adc_oneshot_new_unit(&ac, &adc);
    const pins_t right = {PIN_LCD_SCK, PIN_LCD_MOSI, PIN_LCD_MISO, PIN_LCD_CS, PIN_LCD_DC, PIN_LCD_RST, PIN_TOUCH_CS};
    pins_t w = right;
    bool searched = false;
    while (1)
    {
        printf("WT begin\n");
        int wired = 0;
        int cs = PIN_LCD_CS;
        for (int i = 0; i < (int)(sizeof(H) / sizeof(H[0])); i++)
        {
            int p = i == 3 ? cs : i == 10 ? PIN_BTN_STOP : H[i].p;      // (CS may be on 24 or 22, button A on the other one)
            in(p, 1, 0); esp_rom_delay_us(3000); int u = gpio_get_level(p);
            in(p, 0, 1); esp_rom_delay_us(3000); int d = gpio_get_level(p);
            int ns = (charge_ns(p, true) + charge_ns(p, false)) / 2;
            in(p, 1, 0);
            int need = p == 24 || p == 25 ? 620 : p >= 46 ? 820 : 700;
            if (i < 7 && ns > need) wired++;
            if (p == 20 || p == 21)
            {
                adc_oneshot_chan_cfg_t cc = {.atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT};
                int v = 0, ch = p == 20 ? JOY_ADC_X : JOY_ADC_Y;
                gpio_reset_pin(p); gpio_set_pull_mode(p, GPIO_FLOATING);
                adc_oneshot_config_channel(adc, ch, &cc); esp_rom_delay_us(500); adc_oneshot_read(adc, ch, &v);
                // a working stick (10k) beats the weak pulls: up and down give the same level or a fast charge
                printf("WT pin|%d|%s|%d|%d|%d|%d|adc %d\n", p, H[i].n, u, d, ns, need, v);
            }
            else printf("WT pin|%d|%s|%d|%d|%d|%d|\n", p, H[i].n, u, d, ns, need);
        }
        setup(&right);
        gpio_set_level(right.rst, 0); vTaskDelay(pdMS_TO_TICKS(20)); gpio_set_level(right.rst, 1); vTaskDelay(pdMS_TO_TICKS(130));
        uint8_t b[5];
        readreg(&right, 0xD3, b, 5);
        bool lcd = is_lcd(b);
        printf("WT screen|%d|%02x %02x %02x %02x\n", lcd, b[0], b[1], b[2], b[3]);
        int z = touch_read(&right, 0x84), y = touch_read(&right, 0x90);
        printf("WT touch|%d|%d %d\n", z > 100 && z < 4000, z, y);
        if (!lcd && wired == 7 && !searched)
        {
            searched = true;
            printf("WT searching\n");
            if (swap_search(&w)) printf("WT swapped|SCK is on %d, MOSI on %d, MISO on %d, CS on %d, DC on %d, RESET on %d, T_CS on %d\n", w.sck, w.mosi, w.miso, w.cs, w.dc, w.rst, w.tcs);
        }
        lk_info_t info = {0};
        bool c1 = cam_ping(PIN_CAM_TX, PIN_CAM_RX, &info), c2 = !c1 && cam_ping(PIN_CAM_RX, PIN_CAM_TX, &info);
        printf("WT camera|%d|%s\n", c1 ? 1 : c2 ? 2 : 0, c1 ? info.cam_name : c2 ? "the two wires are swapped" : "no answer");
        int t = 0, h = 0; bool dk = dht(&t, &h);
        printf("WT dht|%d|%d C %d%%\n", dk, t, h);
        printf("WT end\n");
        setup(&right); paint(&right);                 // a color on the screen every round, even without MISO
        vTaskDelay(pdMS_TO_TICKS(300));
    }
}
