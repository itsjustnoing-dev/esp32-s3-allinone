// HW-504 joystick (2 analog axes + click) and the GPIO3 button.
#include "input.h"
#include "topbar.h"
#include "shot.h"
#include "devtest.h"
#include "lcd.h"
#include "ir.h"
#include "syscfg.h"
#include "board.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_timer.h"
#include <stdbool.h>

static adc_oneshot_unit_handle_t adc;
static int joy_cx = 2048, joy_cy = 2048;   // where this stick rests (measured at the start; not every stick rests at 2048)

// Same directions as the fixed DOOM build: Y low = up, X high = left.
#define LOW_T   1000
#define HIGH_T  3100
#define COMBO_MS 1000

// Modules switched off in Boot Manager > Settings read as "not pressed" / "stick in the middle".
static uint32_t test_keys;   // buttons "pressed" by the PC over the USB cable (common/devtest.c)

static int pin_level(gpio_num_t p)
{
    if ((p == PIN_BTN_STOP && (test_keys & TB_STOP)) || (p == PIN_JOY_SW && (test_keys & TB_CLICK)) ||
        (p == PIN_BTN_A && (test_keys & TB_A)) || (p == PIN_BTN_B && (test_keys & TB_B)) ||
        (p == PIN_BTN_START && (test_keys & TB_START)) || (p == PIN_BTN_SELECT && (test_keys & TB_SELECT)))
        return 0;
    if (p == PIN_JOY_SW && !sys_on(SYS_JOY)) return 1;
    if (p == PIN_BTN_STOP && !sys_on(SYS_STOP)) return 1;
#ifdef PIN_BTN_A
    if ((p == PIN_BTN_A || p == PIN_BTN_B || p == PIN_BTN_START || p == PIN_BTN_SELECT) && !sys_on(SYS_BTNS)) return 1;
#endif
    return gpio_get_level(p);
}
static esp_err_t joy_read(adc_oneshot_unit_handle_t a, adc_channel_t ch, int *v)
{
    // test buttons from the PC: Y low = up, X high = left (same directions as the real stick)
    if (ch == JOY_ADC_Y && (test_keys & (TB_UP | TB_DOWN))) { *v = (test_keys & TB_UP) ? 0 : 4095; return ESP_OK; }
    if (ch == JOY_ADC_X && (test_keys & (TB_LEFT | TB_RIGHT))) { *v = (test_keys & TB_LEFT) ? 4095 : 0; return ESP_OK; }
    if (!sys_on(SYS_JOY)) { *v = 2048; return ESP_OK; }
    return adc_oneshot_read(a, ch, v);
}

void input_init(void)
{
    ir_init();   // the infrared remote on GPIO17
    adc_oneshot_unit_init_cfg_t ucfg = {.unit_id = ADC_UNIT_1};
    adc_oneshot_new_unit(&ucfg, &adc);
    adc_oneshot_chan_cfg_t ccfg = {.atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_12};
    adc_oneshot_config_channel(adc, JOY_ADC_X, &ccfg);
    adc_oneshot_config_channel(adc, JOY_ADC_Y, &ccfg);
    if (sys_on(SYS_JOY))
    {
        int sx = 0, sy = 0, v;
        for (int i = 0; i < 16; i++)
        {
            v = 2048; adc_oneshot_read(adc, JOY_ADC_X, &v); sx += v;
            v = 2048; adc_oneshot_read(adc, JOY_ADC_Y, &v); sy += v;
        }
        sx /= 16; sy /= 16;
        if (sx > 1500 && sx < 2600 && sy > 1500 && sy < 2600) { joy_cx = sx; joy_cy = sy; }   // (not held at the start)
    }

    gpio_config_t io = {
        .pin_bit_mask = (1ULL << PIN_JOY_SW) | (1ULL << PIN_BTN_STOP) | (1ULL << PIN_BTN_A) | (1ULL << PIN_BTN_B) |
                        (1ULL << PIN_BTN_START) | (1ULL << PIN_BTN_SELECT),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&io);
}

// The stick: pushed = more than ON away from where it rests, let go = back within OFF (no flicker), and a new
// direction must show up twice in a row (one noisy reading does nothing: the stick no longer moves by itself).
#define JOY_ON  1050
#define JOY_OFF 750
static input_event_t read_direction(void)
{
    static input_event_t now_dir = EV_NONE, cand = EV_NONE;
    int x = 2048, y = 2048, x2 = 2048, y2 = 2048;
    joy_read(adc, JOY_ADC_X, &x);
    joy_read(adc, JOY_ADC_Y, &y);
    joy_read(adc, JOY_ADC_X, &x2);
    joy_read(adc, JOY_ADC_Y, &y2);
    int dx = (x + x2) / 2 - joy_cx, dy = (y + y2) / 2 - joy_cy;   // X high = left, Y low = up
    int ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy;
    input_event_t d = EV_NONE;
    if (ay >= ax)
    {
        input_event_t w = dy < 0 ? EV_UP : EV_DOWN;
        if (ay > (now_dir == w ? JOY_OFF : JOY_ON)) d = w;
    }
    else
    {
        input_event_t w = dx > 0 ? EV_LEFT : EV_RIGHT;
        if (ax > (now_dir == w ? JOY_OFF : JOY_ON)) d = w;
    }
    if (d == now_dir) { cand = EV_NONE; return d; }
    if (d != cand) { cand = d; return now_dir; }   // seen once: wait for a second look
    cand = EV_NONE;
    now_dir = d;
    return d;
}


// The infrared remote: its buttons become the same events as the real buttons.
bool ir_raw_mode;   // true: an app reads the remote itself (ir_get), input_poll leaves it alone
static input_event_t ir_event(void)
{
    if (ir_raw_mode) return EV_NONE;
    switch (ir_action(NULL))
    {
    case IRA_UP: case IRA_PLUS: case IRA_PREV: return EV_UP;
    case IRA_DOWN: case IRA_MINUS: case IRA_NEXT: return EV_DOWN;
    case IRA_LEFT: return EV_LEFT;
    case IRA_RIGHT: return EV_RIGHT;
    case IRA_OK: case IRA_PLAY: return EV_SELECT;
    case IRA_MENU: return EV_SELECT_LONG;
    case IRA_BACK: return EV_STOP;
    default: return EV_NONE;
    }
}

static uint32_t real_now;          // the real buttons right now (TB_* bits, ignoring the Settings)
static int joy_x = 2048, joy_y = 2048;

// The USB test mode: read the PC's buttons, write the real buttons to the log as a code, and let
// the PC ask for a screenshot ("!"). Codes: see common/devtest.h.
static void test_poll(void)
{
    static bool screen_set;
    if (!screen_set)
    {
        screen_set = true;
        devtest_set_screen(lcd_framebuffer(), lcd_width(), lcd_height(), true);
    }
    test_keys = devtest_keys();
    uint32_t real = 0;
    if (gpio_get_level(PIN_BTN_STOP) == 0) real |= TB_STOP;
    if (gpio_get_level(PIN_JOY_SW) == 0) real |= TB_CLICK;
    if (gpio_get_level(PIN_BTN_A) == 0) real |= TB_A;
    if (gpio_get_level(PIN_BTN_B) == 0) real |= TB_B;
    if (gpio_get_level(PIN_BTN_START) == 0) real |= TB_START;
    if (gpio_get_level(PIN_BTN_SELECT) == 0) real |= TB_SELECT;
    int x = 2048, y = 2048;
    adc_oneshot_read(adc, JOY_ADC_X, &x);
    adc_oneshot_read(adc, JOY_ADC_Y, &y);
    joy_x = x, joy_y = y;
    if (y < 1000) real |= TB_UP;
    if (y > 3100) real |= TB_DOWN;
    if (x > 3100) real |= TB_LEFT;
    if (x < 1000) real |= TB_RIGHT;
    devtest_real(real);
    real_now = real;
}

// For the hardware tests: the buttons + the PC's test buttons, ignoring the Settings switches
uint32_t input_buttons_raw(void)
{
    test_poll();
    return real_now | test_keys;
}

void input_joy_raw(int *x, int *y)
{
    test_poll();
    *x = (test_keys & TB_LEFT) ? 4095 : (test_keys & TB_RIGHT) ? 0 : joy_x;
    *y = (test_keys & TB_UP) ? 0 : (test_keys & TB_DOWN) ? 4095 : joy_y;
}

static input_event_t input_poll_inner(void);

// a press while the "time's up" banner shows only closes the banner
// the screen standing tall (phone look): the stick turns with it
static input_event_t turn(input_event_t e)
{
    int r = lcd_rotation();
    if (!r || e < EV_UP || e > EV_RIGHT) return e;
    static const input_event_t right[4] = {EV_RIGHT, EV_LEFT, EV_UP, EV_DOWN};   // up, down, left, right ->
    static const input_event_t left[4] = {EV_LEFT, EV_RIGHT, EV_DOWN, EV_UP};
    return (r == 1 ? right : left)[e - EV_UP];
}
input_event_t input_poll(void) { return turn((input_event_t)topbar_filter(input_poll_inner())); }

static input_event_t input_poll_inner(void)
{
    test_poll();
    int64_t now = esp_timer_get_time() / 1000;
    bool stop = pin_level(PIN_BTN_STOP) == 0;
    bool sw = pin_level(PIN_JOY_SW) == 0;

    // --- GPIO3 + click held together = exit (and swallow everything else while held)
    static int64_t combo_since = 0;
    static bool combo_used = false;     // a combo happened: ignore the releases that follow
    if (stop && sw)
    {
        if (!combo_since) combo_since = now;
        combo_used = true;
        if (now - combo_since >= COMBO_MS)
        {
            combo_since = now + 1000000; // fire once
            return EV_EXIT;
        }
        return EV_NONE;
    }
    combo_since = 0;
    if (combo_used)
    {
        if (!stop && !sw) combo_used = false;
        return EV_NONE;
    }

    // --- A / B / START / SELECT react when pressed (with a little debounce)
    {
        static const gpio_num_t pins[4] = {PIN_BTN_A, PIN_BTN_B, PIN_BTN_START, PIN_BTN_SELECT};
        static const input_event_t evs[4] = {EV_SELECT, EV_STOP, EV_SELECT_LONG, EV_OPTION};
        static bool down[4];
        static int64_t changed[4];
        for (int i = 0; i < 4; i++)
        {
            bool d = pin_level(pins[i]) == 0;
            if (d != down[i] && now - changed[i] > 30)
            {
                down[i] = d;
                changed[i] = now;
                if (d && i < 2) return evs[i];
            }
        }
        // MENU + MODE: a single press comes a moment later, both held = screenshot
        int p = shot_pair(now, down[2], down[3]);
        if (p) return evs[p + 1];
    }

    // --- the infrared remote
    input_event_t irev = ir_event();
    if (irev != EV_NONE) return irev;

    // --- GPIO3: fires when released
    static bool stop_prev = false;
    if (stop_prev && !stop) { stop_prev = stop; return EV_STOP; }
    stop_prev = stop;

    // --- Joystick click: short press = SELECT on release, long press = SELECT_LONG
    static bool sw_prev = false, sw_long_sent = false;
    static int64_t sw_down_at = 0;
    if (!sw_prev && sw) { sw_down_at = now; sw_long_sent = false; }
    if (sw && !sw_long_sent && now - sw_down_at > 700) { sw_long_sent = true; sw_prev = sw; return EV_SELECT_LONG; }
    if (sw_prev && !sw && !sw_long_sent && now - sw_down_at > 25) { sw_prev = sw; return EV_SELECT; }
    sw_prev = sw;
    if (sw) return EV_NONE; // ignore stick movement while clicking

    // --- Directions with auto-repeat that speeds up the longer you hold
    static input_event_t held = EV_NONE;
    static int64_t next_repeat = 0, held_since = 0;
    input_event_t dir = read_direction();
    if (dir == EV_NONE) { held = EV_NONE; return EV_NONE; }
    if (dir != held)
    {
        held = dir;
        held_since = now;
        next_repeat = now + 350;
        return dir;
    }
    if (now >= next_repeat)
    {
        int64_t held_for = now - held_since;
        next_repeat = now + (held_for > 2500 ? 30 : held_for > 1200 ? 60 : 110);
        return dir;
    }
    return EV_NONE;
}

bool input_raw_ab(void) { return gpio_get_level(PIN_BTN_A) == 0 && gpio_get_level(PIN_BTN_B) == 0; }
bool input_raw_stop(void) { return gpio_get_level(PIN_BTN_STOP) == 0; }
