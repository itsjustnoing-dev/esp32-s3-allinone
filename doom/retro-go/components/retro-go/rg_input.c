#include "rg_system.h"
#include "rg_input.h"

#include <stdlib.h>
#include <string.h>
#include <math.h>

#ifdef ESP_PLATFORM
#include <driver/gpio.h>
#include <driver/adc.h>
// This is a lazy way to silence deprecation notices on some esp-idf versions...
// This hardcoded value is the first thing to check if something stops working!
#define ADC_ATTEN_DB_11 3
#else
#include <SDL2/SDL.h>
#endif

#if RG_BATTERY_DRIVER == 1
#include <esp_adc_cal.h>
static esp_adc_cal_characteristics_t adc_chars;
#endif

#ifdef RG_GAMEPAD_ADC_MAP
static rg_keymap_adc_t keymap_adc[] = RG_GAMEPAD_ADC_MAP;
#endif
#ifdef RG_GAMEPAD_GPIO_MAP
static rg_keymap_gpio_t keymap_gpio[] = RG_GAMEPAD_GPIO_MAP;
#endif
#ifdef RG_GAMEPAD_I2C_MAP
static rg_keymap_i2c_t keymap_i2c[] = RG_GAMEPAD_I2C_MAP;
#endif
#ifdef RG_GAMEPAD_KBD_MAP
static rg_keymap_kbd_t keymap_kbd[] = RG_GAMEPAD_KBD_MAP;
#endif
#ifdef RG_GAMEPAD_SERIAL_MAP
static rg_keymap_serial_t keymap_serial[] = RG_GAMEPAD_SERIAL_MAP;
#endif
#ifdef RG_GAMEPAD_VIRT_MAP
static rg_keymap_virt_t keymap_virt[] = RG_GAMEPAD_VIRT_MAP;
#endif
static bool input_task_running = false;
static uint32_t gamepad_state = -1; // _Atomic
static uint32_t gamepad_mapped = 0;
static rg_battery_t battery_state = {0};

#define UPDATE_GLOBAL_MAP(keymap)                 \
    for (size_t i = 0; i < RG_COUNT(keymap); ++i) \
        gamepad_mapped |= keymap[i].key;          \

#if defined(ESP_PLATFORM) && defined(RG_TOUCH_XPT2046_CS) && !defined(RG_TOUCH_DISABLED)
#include <driver/spi_master.h>
#include <nvs.h>
// XPT2046 touch screen: the same driver and calibration as the other apps of the all-in-one device
// (calibrate in Boot Manager > Settings > Calibrate touch; stored in NVS "touch"/"cal").
// While playing, the screen is cut in a 3x2 grid and each part acts like a button (RG_TOUCH_ZONES).
// In menus a tap picks the item you tap (see rg_gui.c).
// No pen-IRQ pin: GPIO17 is the IR receiver now. A real touch is found with the pressure reading.
#define TOUCH_ON 1
static const rg_key_t touch_zones[6] = RG_TOUCH_ZONES;
static spi_device_handle_t touch_dev = NULL;
static struct { float a, b, c, d, e, f; } touch_cal;   // screen x = a*rx + b*ry + c, y = d*rx + e*ry + f
static bool touch_ok;                                    // calibrated and switched on
static volatile bool touch_zones_on = true;
static volatile int touch_x = -1, touch_y = -1;          // where the finger is now (-1 = not touching)
static volatile int tap_x = -1, tap_y = -1;              // the last tap (finger lifted)

static void touch_load(void)
{
    nvs_handle_t h;
    touch_ok = false;
    if (nvs_open("touch", NVS_READONLY, &h) != ESP_OK)
        return;
    size_t len = sizeof(touch_cal);
    bool cal = nvs_get_blob(h, "cal", &touch_cal, &len) == ESP_OK && len == sizeof(touch_cal);
    uint8_t off = 0;
    nvs_get_u8(h, "off", &off);
    nvs_close(h);
    touch_ok = cal && !off;
    RG_LOGI("Touch screen: %s", touch_ok ? "on" : cal ? "switched off" : "not calibrated (Boot Manager > Settings)");
}

static int touch_read_channel(uint8_t cmd)
{
    spi_transaction_t t = {
        .length = 24,
        .flags = SPI_TRANS_USE_TXDATA | SPI_TRANS_USE_RXDATA,
        .tx_data = {cmd, 0, 0, 0},
    };
    // Queued (interrupt) transfer, like the screen driver on the same SPI bus. A *polling* transfer
    // here sometimes jammed the screen's queued transfers: start screen crash "display" / DOOM froze.
    if (spi_device_transmit(touch_dev, &t) != ESP_OK)
        return -1;
    return ((t.rx_data[1] << 8) | t.rx_data[2]) >> 3;
}

static int cmp_int(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }

static bool touch_read_raw(int *rx, int *ry)
{
    // pressure: a real touch gives a middle value, no touch (or a broken wire) gives 0 or 4095
    int z1 = touch_read_channel(0xB0);
    int z2 = touch_read_channel(0xC0);
    if (z1 < 90 || z1 > 4000 || z2 < z1) { touch_read_channel(0x90); return false; }
    int xs[5], ys[5];
    for (int i = 0; i < 5; i++) { xs[i] = touch_read_channel(0xD0); ys[i] = touch_read_channel(0x90); }
    z1 = touch_read_channel(0xB0);
    touch_read_channel(0x90);
    if (z1 < 90 || z1 > 4000)
        return false;
    qsort(xs, 5, sizeof(int), cmp_int);
    qsort(ys, 5, sizeof(int), cmp_int);
    if (xs[3] - xs[1] > 120 || ys[3] - ys[1] > 120)
        return false; // noisy: ignore
    if (xs[2] < 30 || xs[2] > 4070 || ys[2] < 30 || ys[2] > 4070)
        return false;
    *rx = xs[2];
    *ry = ys[2];
    return true;
}

static uint32_t touch_read_keys(void)
{
    if (!touch_ok)
        return 0;
    if (!touch_dev)
    {
        // The bus is created by the display driver, so we attach once everything is started.
        if (!rg_system_get_app()->initialized)
            return 0;
        const spi_device_interface_config_t cfg = {
            .clock_speed_hz = 1000000,
            .mode = 0,
            .spics_io_num = RG_TOUCH_XPT2046_CS,
            .queue_size = 1,
        };
        if (spi_bus_add_device(RG_TOUCH_XPT2046_HOST, &cfg, &touch_dev) != ESP_OK)
        {
            touch_dev = NULL;
            return 0;
        }
    }
    static int count, lx, ly;
    static bool zoned;   // this touch started as a game button: lifting it isn't a menu tap
    int rx, ry;
    if (!touch_read_raw(&rx, &ry))
    {
        if (count >= 2 && !zoned) { tap_x = lx; tap_y = ly; }   // 2+ readings = a real tap
        count = 0;
        touch_x = touch_y = -1;
        return 0;
    }
    int sx = (int)(touch_cal.a * rx + touch_cal.b * ry + touch_cal.c);
    int sy = (int)(touch_cal.d * rx + touch_cal.e * ry + touch_cal.f);
    sx = RG_MIN(RG_MAX(sx, 0), RG_SCREEN_WIDTH - 1);
    sy = RG_MIN(RG_MAX(sy, 0), RG_SCREEN_HEIGHT - 1);
    touch_x = lx = sx;
    touch_y = ly = sy;
    if (count == 0)
        zoned = touch_zones_on;
    count++;
    if (!touch_zones_on || count < 2)
        return 0;
    int col = sx * 3 / RG_SCREEN_WIDTH;
    int row = sy * 2 / RG_SCREEN_HEIGHT;
    return touch_zones[row * 3 + col];
}
#else
#define TOUCH_ON 0
#endif

bool rg_input_touch_ready(void)
{
#if TOUCH_ON
    return touch_ok;
#else
    return false;
#endif
}

bool rg_input_touch_read(int *x, int *y)
{
#if TOUCH_ON
    int tx = touch_x, ty = touch_y;
    if (tx < 0)
        return false;
    *x = tx;
    *y = ty;
    return true;
#else
    return false;
#endif
}

bool rg_input_touch_tap(int *x, int *y)
{
#if TOUCH_ON
    int tx = tap_x, ty = tap_y;
    if (tx < 0)
        return false;
    tap_x = tap_y = -1;
    *x = tx;
    *y = ty;
    return true;
#else
    return false;
#endif
}

void rg_input_touch_zones(bool on)
{
#if TOUCH_ON
    touch_zones_on = on;
    if (!on) tap_x = tap_y = -1;   // forget old taps
#endif
}

#ifdef RG_ALLINONE
// Module switches from Boot Manager > Settings (common/syscfg.c)
#include "syscfg.h"
static bool use_joy = true, use_btns = true, use_stop = true;
static bool pin_allowed(int num)
{
    if (num == 3) return use_stop;          // the GPIO3 button
    if (num == 21) return use_joy;          // joystick click
    return use_btns;                        // A, B, START, SELECT
}

#ifdef ESP_PLATFORM
// Test mode over the USB cable (common/devtest.c): the PC can press buttons and get screenshots.
// The button bits are the same as RG_KEY_*.
#include "devtest.h"
static uint32_t serial_keys(void) { return devtest_keys(); }
#endif
#endif

#ifdef ESP_PLATFORM
static inline int adc_get_raw(adc_unit_t unit, adc_channel_t channel)
{
    if (unit == ADC_UNIT_1)
    {
        return adc1_get_raw(channel);
    }
    else if (unit == ADC_UNIT_2)
    {
        int adc_raw_value = -1;
        if (adc2_get_raw(channel, ADC_WIDTH_MAX - 1, &adc_raw_value) != ESP_OK)
            RG_LOGE("ADC2 reading failed, this can happen while wifi is active.");
        return adc_raw_value;
    }
    RG_LOGE("Invalid ADC unit %d", (int)unit);
    return -1;
}
#endif

bool rg_input_read_battery_raw(rg_battery_t *out)
{
    uint32_t raw_value = 0;
    bool present = true;
    bool charging = false;

#if RG_BATTERY_DRIVER == 1 /* ADC */
    for (int i = 0; i < 4; ++i)
    {
        int value = adc_get_raw(RG_BATTERY_ADC_UNIT, RG_BATTERY_ADC_CHANNEL);
        if (value < 0)
            return false;
        raw_value += esp_adc_cal_raw_to_voltage(value, &adc_chars);
    }
    raw_value /= 4;
#elif RG_BATTERY_DRIVER == 2 /* I2C */
    uint8_t data[5];
    if (!rg_i2c_read(0x20, -1, &data, 5))
        return false;
    raw_value = data[4];
    charging = data[4] == 255;
#else
    return false;
#endif

    if (!out)
        return true;

    *out = (rg_battery_t){
        .level = RG_MAX(0.f, RG_MIN(100.f, RG_BATTERY_CALC_PERCENT(raw_value))),
        .volts = RG_BATTERY_CALC_VOLTAGE(raw_value),
        .present = present,
        .charging = charging,
    };
    return true;
}

bool rg_input_read_gamepad_raw(uint32_t *out)
{
    uint32_t state = 0;

#if defined(RG_GAMEPAD_ADC_MAP)
    static int old_adc_values[RG_COUNT(keymap_adc)];
    for (size_t i = 0; i < RG_COUNT(keymap_adc); ++i)
    {
        const rg_keymap_adc_t *mapping = &keymap_adc[i];
#ifdef RG_ALLINONE
        if (!use_joy)
            break;
#endif
        int value = adc_get_raw(mapping->unit, mapping->channel);
        if (value >= mapping->min && value <= mapping->max)
        {
            if (abs(old_adc_values[i] - value) < RG_GAMEPAD_ADC_FILTER_WINDOW)
                state |= mapping->key;
            // else
            //     RG_LOGD("Rejected input: %d", old_adc_values[i] - value);
            old_adc_values[i] = value;
        }
    }
#endif

#if defined(RG_GAMEPAD_GPIO_MAP)
    for (size_t i = 0; i < RG_COUNT(keymap_gpio); ++i)
    {
        const rg_keymap_gpio_t *mapping = &keymap_gpio[i];
#ifdef RG_ALLINONE
        if (!pin_allowed(mapping->num))
            continue;
#endif
        if (gpio_get_level(mapping->num) == mapping->level)
            state |= mapping->key;
    }
#endif

#if defined(RG_GAMEPAD_I2C_MAP)
    uint32_t buttons = 0;
#if defined(RG_I2C_GPIO_DRIVER)
    int data0 = rg_i2c_gpio_read_port(0), data1 = rg_i2c_gpio_read_port(1);
    if (data0 > -1) // && data1 > -1)
    {
        buttons = (data1 << 8) | (data0);
#elif defined(RG_TARGET_T_DECK_PLUS)
    uint8_t data[5];
    if (rg_i2c_read(T_DECK_KBD_ADDRESS, -1, &data, 5))
    {
        buttons = ((data[0] << 25) | (data[1] << 18) | (data[2] << 11) | ((data[3] & 0xF8) << 4) | (data[4]));
#else
    uint8_t data[5];
    if (rg_i2c_read(RG_I2C_GPIO_ADDR, -1, &data, 5))
    {
        buttons = (data[2] << 8) | (data[1]);
#endif
        for (size_t i = 0; i < RG_COUNT(keymap_i2c); ++i)
        {
            const rg_keymap_i2c_t *mapping = &keymap_i2c[i];
            if (((buttons >> mapping->num) & 1) == mapping->level)
                state |= mapping->key;
        }
    }
#endif

#if defined(RG_GAMEPAD_KBD_MAP)
#ifdef RG_TARGET_SDL2
    int numkeys = 0;
    const uint8_t *keys = SDL_GetKeyboardState(&numkeys);
    for (size_t i = 0; i < RG_COUNT(keymap_kbd); ++i)
    {
        const rg_keymap_kbd_t *mapping = &keymap_kbd[i];
        if (mapping->src < 0 || mapping->src >= numkeys)
            continue;
        if (keys[mapping->src])
            state |= mapping->key;
    }
#else
#warning "not implemented"
#endif
#endif

#if defined(RG_GAMEPAD_SERIAL_MAP)
    gpio_set_level(RG_GPIO_GAMEPAD_LATCH, 0);
    rg_usleep(5);
    gpio_set_level(RG_GPIO_GAMEPAD_LATCH, 1);
    rg_usleep(1);
    uint32_t buttons = 0;
    for (int i = 0; i < 16; i++)
    {
        buttons |= gpio_get_level(RG_GPIO_GAMEPAD_DATA) << (15 - i);
        gpio_set_level(RG_GPIO_GAMEPAD_CLOCK, 0);
        rg_usleep(1);
        gpio_set_level(RG_GPIO_GAMEPAD_CLOCK, 1);
        rg_usleep(1);
    }
    for (size_t i = 0; i < RG_COUNT(keymap_serial); ++i)
    {
        const rg_keymap_serial_t *mapping = &keymap_serial[i];
        if (((buttons >> mapping->num) & 1) == mapping->level)
            state |= mapping->key;
    }
#endif

#ifdef RG_ALLINONE
    {
        // HW-504 joystick: pushing the stick hard can press its click (RG_KEY_X = run / OK) by accident.
        // A click that starts while the stick is already pushed is ignored until it's let go.
        // (To run: press the click first, then push - or use the "run" touch zone.)
        static bool click_prev, ignore_click;
        bool click = state & RG_KEY_X;
        bool pushed = state & (RG_KEY_UP | RG_KEY_DOWN | RG_KEY_LEFT | RG_KEY_RIGHT);
        if (click && !click_prev && pushed)
            ignore_click = true;
        if (!click)
            ignore_click = false;
        click_prev = click;
        if (ignore_click)
            state &= ~RG_KEY_X;
    }
#endif

#if defined(ESP_PLATFORM) && defined(RG_TOUCH_XPT2046_CS) && !defined(RG_TOUCH_DISABLED)
    state |= touch_read_keys();
#endif
#if defined(RG_ALLINONE) && defined(ESP_PLATFORM)
    {
        // every change of the real buttons goes to the log as a code, e.g. "buttons #0104"
        devtest_real(state);
    }
    state |= serial_keys();
#endif

#if defined(RG_GAMEPAD_VIRT_MAP)
    for (size_t i = 0; i < RG_COUNT(keymap_virt); ++i)
    {
        if (state == keymap_virt[i].src)
            state = keymap_virt[i].key;
    }
#endif

#if defined(RG_BOOTMENU_COMBO)
    // The all-in-one board has no START button, and only DOOM uses X and Y. So in the console players
    // (Retro Games): the joystick click (X) is also START, and the "B" button (Y) is also B.
    static int console = -1;
    if (console < 0)
        console = strcmp(RG_PROJECT_APP, "prboom-go") != 0;
    if (console)
    {
        if (state & RG_KEY_X) state |= RG_KEY_START;
        if (state & RG_KEY_Y) state |= RG_KEY_B;
    }
#endif

    if (out)
        *out = state;
    return true;
}

#if defined(ESP_PLATFORM) && defined(RG_BOOTMENU_COMBO)
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <esp_system.h>
static void exit_to_bootmenu(void)
{
    // Black screen + "Loading...", then restart into the Boot Manager (restart = clean RAM)
    rg_display_clear_rect(0, 0, RG_SCREEN_WIDTH, RG_SCREEN_HEIGHT, 0x0000);
    rg_gui_draw_text(0, RG_SCREEN_HEIGHT / 2 - 8, RG_SCREEN_WIDTH, "Loading...", C_WHITE, C_BLACK, RG_TEXT_ALIGN_CENTER);
    rg_task_delay(300);
    const esp_partition_t *bm = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, NULL);
    if (bm)
        esp_ota_set_boot_partition(bm);
    esp_restart();
}
#endif

static void input_task(void *arg)
{
    uint8_t debounce[RG_KEY_COUNT];
    uint32_t local_gamepad_state = 0;
    uint32_t state;
    int64_t next_battery_update = 0;

    // Start the task with debounce history full to allow a button held during boot to be detected
    memset(debounce, 0xFF, sizeof(debounce));
    input_task_running = true;

    while (input_task_running)
    {
        if (rg_input_read_gamepad_raw(&state))
        {
            for (int i = 0; i < RG_KEY_COUNT; ++i)
            {
                uint32_t val = ((debounce[i] << 1) | ((state >> i) & 1));
                debounce[i] = val & 0xFF;

                if ((val & ((1 << RG_GAMEPAD_DEBOUNCE_PRESS) - 1)) == ((1 << RG_GAMEPAD_DEBOUNCE_PRESS) - 1))
                {
                    local_gamepad_state |= (1 << i); // Pressed
                }
                else if ((val & ((1 << RG_GAMEPAD_DEBOUNCE_RELEASE) - 1)) == 0)
                {
                    local_gamepad_state &= ~(1 << i); // Released
                }
            }
            gamepad_state = local_gamepad_state;
        }

#if defined(ESP_PLATFORM) && defined(RG_BOOTMENU_COMBO)
        {
            static int64_t combo_since = 0;
            if ((local_gamepad_state & (RG_KEY_A | RG_KEY_X)) == (RG_KEY_A | RG_KEY_X))
            {
                if (!combo_since)
                    combo_since = rg_system_timer();
                else if (rg_system_timer() - combo_since > 1000000)
                    exit_to_bootmenu();
            }
            else
                combo_since = 0;
        }
#endif

        if (rg_system_timer() >= next_battery_update)
        {
            rg_battery_t temp = {0};
            if (rg_input_read_battery_raw(&temp))
            {
                if (fabsf(battery_state.level - temp.level) < RG_BATTERY_UPDATE_THRESHOLD)
                    temp.level = battery_state.level;
                if (fabsf(battery_state.volts - temp.volts) < RG_BATTERY_UPDATE_THRESHOLD_VOLT)
                    temp.volts = battery_state.volts;
            }
            battery_state = temp;
            next_battery_update = rg_system_timer() + 2 * 1000000; // update every 2 seconds
        }

        rg_task_delay(10);
    }

    input_task_running = false;
    gamepad_state = -1;
}

void rg_input_init(void)
{
    RG_ASSERT(!input_task_running, "Input already initialized!");
#ifdef RG_ALLINONE
    use_joy = sys_on(SYS_JOY);
    use_btns = sys_on(SYS_BTNS);
    use_stop = sys_on(SYS_STOP);
#endif

#if defined(RG_GAMEPAD_ADC_MAP)
    RG_LOGI("Initializing ADC gamepad driver...");
    adc1_config_width(ADC_WIDTH_MAX - 1);
    for (size_t i = 0; i < RG_COUNT(keymap_adc); ++i)
    {
        const rg_keymap_adc_t *mapping = &keymap_adc[i];
        if (mapping->unit == ADC_UNIT_1)
            adc1_config_channel_atten(mapping->channel, mapping->atten);
        else if (mapping->unit == ADC_UNIT_2)
            adc2_config_channel_atten(mapping->channel, mapping->atten);
        else
            RG_LOGE("Invalid ADC unit %d!", (int)mapping->unit);
    }
    UPDATE_GLOBAL_MAP(keymap_adc);
#endif

#if defined(RG_GAMEPAD_GPIO_MAP)
    RG_LOGI("Initializing GPIO gamepad driver...");
    for (size_t i = 0; i < RG_COUNT(keymap_gpio); ++i)
    {
        const rg_keymap_gpio_t *mapping = &keymap_gpio[i];
        gpio_set_direction(mapping->num, GPIO_MODE_INPUT);
        if (mapping->pullup && mapping->pulldown)
            gpio_set_pull_mode(mapping->num, GPIO_PULLUP_PULLDOWN);
        else if (mapping->pullup || mapping->pulldown)
            gpio_set_pull_mode(mapping->num, mapping->pullup ? GPIO_PULLUP_ONLY : GPIO_PULLDOWN_ONLY);
        else
            gpio_set_pull_mode(mapping->num, GPIO_FLOATING);
    }
    UPDATE_GLOBAL_MAP(keymap_gpio);
#endif

#if defined(RG_GAMEPAD_I2C_MAP)
    RG_LOGI("Initializing I2C gamepad driver...");
    rg_i2c_init();
#if defined(RG_I2C_GPIO_DRIVER)
    for (size_t i = 0; i < RG_COUNT(keymap_i2c); ++i)
    {
        const rg_keymap_i2c_t *mapping = &keymap_i2c[i];
        if (mapping->pullup)
            rg_i2c_gpio_set_direction(mapping->num, RG_GPIO_INPUT_PULLUP);
        else
            rg_i2c_gpio_set_direction(mapping->num, RG_GPIO_INPUT);
    }
#elif defined(RG_TARGET_T_DECK_PLUS)
    rg_i2c_write_byte(T_DECK_KBD_ADDRESS, -1, T_DECK_KBD_MODE_RAW_CMD);
#endif
    UPDATE_GLOBAL_MAP(keymap_i2c);
#endif

#if defined(RG_GAMEPAD_KBD_MAP)
    RG_LOGI("Initializing KBD gamepad driver...");
    UPDATE_GLOBAL_MAP(keymap_kbd);
#endif

#if defined(RG_GAMEPAD_SERIAL_MAP)
    RG_LOGI("Initializing SERIAL gamepad driver...");
    gpio_set_direction(RG_GPIO_GAMEPAD_CLOCK, GPIO_MODE_OUTPUT);
    gpio_set_direction(RG_GPIO_GAMEPAD_LATCH, GPIO_MODE_OUTPUT);
    gpio_set_direction(RG_GPIO_GAMEPAD_DATA, GPIO_MODE_INPUT);
    gpio_set_level(RG_GPIO_GAMEPAD_LATCH, 0);
    gpio_set_level(RG_GPIO_GAMEPAD_CLOCK, 1);
    UPDATE_GLOBAL_MAP(keymap_serial);
#endif


#if RG_BATTERY_DRIVER == 1 /* ADC */
    RG_LOGI("Initializing ADC battery driver...");
    if (RG_BATTERY_ADC_UNIT == ADC_UNIT_1)
    {
        adc1_config_width(ADC_WIDTH_MAX - 1); // there is no adc2_config_width
        adc1_config_channel_atten(RG_BATTERY_ADC_CHANNEL, ADC_ATTEN_DB_11);
        esp_adc_cal_characterize(ADC_UNIT_1, ADC_ATTEN_DB_11, ADC_WIDTH_MAX - 1, 1100, &adc_chars);
    }
    else if (RG_BATTERY_ADC_UNIT == ADC_UNIT_2)
    {
        adc2_config_channel_atten(RG_BATTERY_ADC_CHANNEL, ADC_ATTEN_DB_11);
        esp_adc_cal_characterize(ADC_UNIT_2, ADC_ATTEN_DB_11, ADC_WIDTH_MAX - 1, 1100, &adc_chars);
    }
    else
    {
        RG_LOGE("Only ADC1 and ADC2 are supported for ADC battery driver!");
    }
#endif

#if defined(ESP_PLATFORM) && defined(RG_TOUCH_XPT2046_CS) && !defined(RG_TOUCH_DISABLED)
    RG_LOGI("Initializing XPT2046 touch driver...");
    touch_load();
#ifdef RG_ALLINONE
    if (!sys_on(SYS_TOUCH))
        touch_ok = false;
#endif
    for (size_t i = 0; i < RG_COUNT(touch_zones); ++i)
        gamepad_mapped |= touch_zones[i];
#endif

    // The first read returns bogus data in some drivers, waste it.
    rg_input_read_gamepad_raw(NULL);

    // Start background polling
    rg_task_create("rg_input", &input_task, NULL, 3 * 1024, RG_TASK_PRIORITY_6, 1);
    while (gamepad_state == -1)
        rg_task_yield();
    RG_LOGI("Input ready. state=" PRINTF_BINARY_16 "\n", PRINTF_BINVAL_16(gamepad_state));
}

void rg_input_deinit(void)
{
    input_task_running = false;
    // while (gamepad_state != -1)
    //     rg_task_yield();
    RG_LOGI("Input terminated.\n");
}

bool rg_input_key_is_present(rg_key_t mask)
{
    return (gamepad_mapped & mask) == mask;
}

uint32_t rg_input_read_gamepad(void)
{
#ifdef RG_TARGET_SDL2
    SDL_PumpEvents();
#endif
    return gamepad_state;
}

bool rg_input_key_is_pressed(rg_key_t mask)
{
    return (bool)(rg_input_read_gamepad() & mask);
}

bool rg_input_wait_for_key(rg_key_t mask, bool pressed, int timeout_ms)
{
    int64_t expiration = timeout_ms < 0 ? INT64_MAX : (rg_system_timer() + timeout_ms * 1000);
    while (rg_input_key_is_pressed(mask) != pressed)
    {
        if (rg_system_timer() > expiration)
            return false;
        rg_task_delay(10);
    }
    return true;
}

rg_battery_t rg_input_read_battery(void)
{
    return battery_state;
}

const char *rg_input_get_key_name(rg_key_t key)
{
    switch (key)
    {
    case RG_KEY_UP: return "Up";
    case RG_KEY_RIGHT: return "Right";
    case RG_KEY_DOWN: return "Down";
    case RG_KEY_LEFT: return "Left";
    case RG_KEY_SELECT: return "Select";
    case RG_KEY_START: return "Start";
    case RG_KEY_MENU: return "Menu";
    case RG_KEY_OPTION: return "Option";
    case RG_KEY_A: return "A";
    case RG_KEY_B: return "B";
    case RG_KEY_X: return "X";
    case RG_KEY_Y: return "Y";
    case RG_KEY_L: return "Left Shoulder";
    case RG_KEY_R: return "Right Shoulder";
    case RG_KEY_NONE: return "None";
    default: return "Unknown";
    }
}
