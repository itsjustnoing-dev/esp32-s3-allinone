// System settings: see syscfg.h
#include "syscfg.h"
#include "nvs_flash.h"
#include "nvs.h"
#include <stdint.h>
#include "driver/gpio.h"
#include "hal/gpio_ll.h"
#include "esp_cpu.h"
#include "esp_rom_sys.h"
#include "esp_attr.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "sdkconfig.h"
#if CONFIG_IDF_TARGET_ESP32P4
#include "p4.h"
#endif

static const char *const keys[SYS_COUNT] = {
    "touch", "joy", "btns", "stop", "ir", "mpu", "dht", "sound", "cam", "wifi",
    "linkspd", "autostart", "autodelay", "theme", "clock24", "statusbar", "volume", "topbar", "look", "mode",
    "splash", "bootsnd", "navbar", "bigtouch", "flip", "bright", "webui", "joydir",
};
#if CONFIG_IDF_TARGET_ESP32P4
#define FLIP_DEFAULT 1
#define JOYDIR_DEFAULT 1      // (the stick is mounted a quarter turn around: up/down and left/right swapped, not reversed)
#else
#define FLIP_DEFAULT 0
#define JOYDIR_DEFAULT 0
#endif
static const int32_t defs[SYS_COUNT] = {
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    2, 0, 5, 0, 1, 0, 70, 0, 0, 0,
    1, 1, 0, 1, FLIP_DEFAULT, 100, 1, JOYDIR_DEFAULT,
};
static int32_t vals[SYS_COUNT];
static bool loaded;

// (the order keeps the old choices: Ocean = Blue, Mint = Teal, Grape = Purple, Sunset = Orange, Cherry = Red, Lime = Green)
const char *const sys_theme_name[SYS_THEMES] = {"Blue", "Teal", "Purple", "Orange", "Red", "Green", "Pink", "Yellow"};
static const unsigned theme_rgb[SYS_THEMES] = {0x3A8EE6, 0x39D6C2, 0xA97CFF, 0xFF9F43, 0xFF5C5C, 0x5BD16A, 0xFF6FB5, 0xFFD43B};

unsigned sys_theme_rgb(int t) { return theme_rgb[t >= 0 && t < SYS_THEMES ? t : 0]; }

int sys_default(sys_id_t id) { return id < SYS_COUNT ? defs[id] : 0; }

#if CONFIG_IDF_TARGET_ESP32P4
// the ESP32-P4-NANO: no colored LED, but its own sound chip and a power line for some pins
void sys_board_led_off(void) { p4_board_init(); }
void sys_i2s_soft_pins(int mck, int bck, int ws, int dout) { p4_volume(sys_volume()); p4_codec_start(); }   // (every program calls this when I2S runs)
#else
// The little colored LED on the ESP board (a WS2812 on GPIO48, or GPIO38 on newer boards) shares its pin with the
// motion sensor wires. The sensor's signals can switch it on by accident (white, green...). 24 "0" bits = off.
// the 24 bits, from IRAM: running from flash, the first bit could come out too long = a "1" = the green part on
static IRAM_ATTR void led_bits_zero(int pin)
{
    static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
    const uint32_t hi = CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ * 35 / 100, lo = CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ * 90 / 100;
    portENTER_CRITICAL(&mux);
    for (int b = 0; b < 24; b++)
    {
        uint32_t t = esp_cpu_get_cycle_count();
        gpio_ll_set_level(&GPIO, pin, 1);
        while (esp_cpu_get_cycle_count() - t < hi) {}
        t = esp_cpu_get_cycle_count();
        gpio_ll_set_level(&GPIO, pin, 0);
        while (esp_cpu_get_cycle_count() - t < lo) {}
    }
    portEXIT_CRITICAL(&mux);
}

static void led_frame_off(int pin)
{
    gpio_config_t c = {.pin_bit_mask = 1ULL << pin, .mode = GPIO_MODE_OUTPUT};
    gpio_config(&c);
    gpio_set_level(pin, 0);
    esp_rom_delay_us(300);                        // "reset": the LED gets ready for new colors
    led_bits_zero(pin);
    esp_rom_delay_us(300);                        // stays low long enough: the LED takes the new color (off)
    led_bits_zero(pin);                           // (twice, to be sure)
    esp_rom_delay_us(300);
    // the pin STAYS LOW. (Letting go of it made the pull-up pull it high: the LED reads a long "high" as a "1",
    // the first color it gets is green -> the green light that stayed on.)
}

void sys_board_led_off(void)
{
    led_frame_off(48);
    led_frame_off(38);
}

void sys_i2s_soft_pins(int mck, int bck, int ws, int dout)
{
    int pins[4] = {mck, bck, ws, dout};
    for (int i = 0; i < 4; i++)
        if (pins[i] >= 0) gpio_set_drive_capability(pins[i], GPIO_DRIVE_CAP_1);
}
#endif

static void load(void)
{
    if (loaded) return;
    loaded = true;
    static bool led_done;
    if (!led_done) { led_done = true; sys_board_led_off(); }   // every program switches the board LED off at start
    for (int i = 0; i < SYS_COUNT; i++) vals[i] = defs[i];
    nvs_flash_init();   // fine if it was done already
    nvs_handle_t h;
    if (nvs_open("sys", NVS_READONLY, &h) == ESP_OK)
    {
        for (int i = 0; i < SYS_COUNT; i++) nvs_get_i32(h, keys[i], &vals[i]);
        nvs_close(h);
    }
    // the touch screen switch lives with the touch calibration (the touch driver reads it there)
    if (nvs_open("touch", NVS_READONLY, &h) == ESP_OK)
    {
        uint8_t off = 0;
        if (nvs_get_u8(h, "off", &off) == ESP_OK) vals[SYS_TOUCH] = !off;
        nvs_close(h);
    }
}

int sys_get(sys_id_t id)
{
    if (id >= SYS_COUNT) return 0;
    load();
    return vals[id];
}

void sys_set(sys_id_t id, int value)
{
    if (id >= SYS_COUNT) return;
    load();
    vals[id] = value;
    nvs_handle_t h;
    if (id == SYS_TOUCH)
    {
        if (nvs_open("touch", NVS_READWRITE, &h) == ESP_OK)
        {
            nvs_set_u8(h, "off", value ? 0 : 1);
            nvs_commit(h);
            nvs_close(h);
        }
        return;
    }
    if (nvs_open("sys", NVS_READWRITE, &h) == ESP_OK)
    {
        nvs_set_i32(h, keys[id], value);
        nvs_commit(h);
        nvs_close(h);
    }
}

// ---- sliders
static volatile uint32_t soon;               // which settings still have to be saved
static void save_soon(void)
{
    for (int i = 0; i < SYS_COUNT; i++)
        if (soon & (1u << i)) { soon &= ~(1u << i); sys_set(i, vals[i]); }
}
static void save_tick(void *arg) { save_soon(); }
void sys_set_soon(sys_id_t id, int value)
{
    if (id >= SYS_COUNT) return;
    load();
    if (vals[id] == value) return;
    vals[id] = value;
    soon |= 1u << id;
    static esp_timer_handle_t t;
    if (!t)
    {
        const esp_timer_create_args_t a = {.callback = save_tick, .name = "save"};
        if (esp_timer_create(&a, &t) != ESP_OK) { t = NULL; save_soon(); return; }
        esp_register_shutdown_handler(save_soon);   // (another program starts before it was saved)
    }
    esp_timer_stop(t);
    esp_timer_start_once(t, 900000);
}

int sys_volume(void) { int v = sys_get(SYS_VOLUME); return v < 0 || v > 100 ? defs[SYS_VOLUME] : v; }
void sys_volume_set(int v)
{
    v = v < 0 ? 0 : v > 100 ? 100 : v;
    sys_set_soon(SYS_VOLUME, v);
#if CONFIG_IDF_TARGET_ESP32P4
    p4_volume(v);
#endif
}
float sys_volume_gain(void)
{
#if CONFIG_IDF_TARGET_ESP32P4
    return 1;
#else
    int v = sys_volume();
    return v * v / 10000.0f;                 // (squared feels more natural to the ear)
#endif
}

void sys_reset(void)
{
    nvs_handle_t h;
    if (nvs_open("sys", NVS_READWRITE, &h) == ESP_OK)
    {
        nvs_erase_all(h);
        nvs_commit(h);
        nvs_close(h);
    }
    if (nvs_open("touch", NVS_READWRITE, &h) == ESP_OK)
    {
        nvs_set_u8(h, "off", 0);
        nvs_commit(h);
        nvs_close(h);
    }
    loaded = false;
    load();
}

unsigned char sys_madctl(int r)
{
    static const unsigned char m[3] = {0x68, 0x08, 0xC8};
    return m[r >= 0 && r < 3 ? r : 0] ^ (sys_on(SYS_FLIP) ? 0xC0 : 0);   // (both directions mirrored = half a turn)
}

void sys_backlight(void)
{
#if CONFIG_IDF_TARGET_ESP32P4
    p4_backlight(sys_get(SYS_BRIGHT));
#endif
}

int sys_link_hz(void)
{
    static const int hz[4] = {8000000, 20000000, 26666666, 40000000};
    int s = sys_get(SYS_LINK_SPEED);
    return hz[s >= 0 && s < 4 ? s : 2];
}

#if CONFIG_IDF_TARGET_ESP32P4
#include "board_p4.h"
esp_err_t sys_joy_read(adc_oneshot_unit_handle_t adc, adc_channel_t ch, int *v)
{
    int d = sys_get(SYS_JOYDIR);
    bool y = ch == JOY_ADC_Y, from_y = y != (bool)(d & 1);
    esp_err_t e = adc_oneshot_read(adc, from_y ? JOY_ADC_Y : JOY_ADC_X, v);
    if (e == ESP_OK && (d & (y ? 4 : 2))) *v = 4095 - *v;
    return e;
}
#endif
#if CONFIG_IDF_TARGET_ESP32P4
#define JOY_PIN_X GPIO_NUM_20
#define JOY_PIN_Y GPIO_NUM_21
#else
#define JOY_PIN_X GPIO_NUM_1
#define JOY_PIN_Y GPIO_NUM_2
#endif
static bool joy_seen;
// a weak pull-up: a real stick hardly feels it, but a loose wire goes all the way up instead of floating around
void sys_joy_pull(bool on)
{
    gpio_set_pull_mode(JOY_PIN_X, on ? GPIO_PULLUP_ONLY : GPIO_FLOATING);
    gpio_set_pull_mode(JOY_PIN_Y, on ? GPIO_PULLUP_ONLY : GPIO_FLOATING);
    esp_rom_delay_us(300);
}
void sys_joy_seen(void) { joy_seen = true; sys_joy_pull(false); }
int sys_joy_guard(bool y_axis, int v)
{
    if (joy_seen) return v;
    static int last[2] = {0, 0};
    static bool pulled;
    if (!pulled) { pulled = true; sys_joy_pull(true); return 2048; }
    static int64_t since;
    last[y_axis] = v;
    int64_t now = esp_timer_get_time();
    bool middle = last[0] > 1400 && last[0] < 2700 && last[1] > 1400 && last[1] < 2700;
    if (!middle) since = 0;
    else if (!since) since = now;
    else if (now - since > 400000) sys_joy_seen();
    return 2048;
}
