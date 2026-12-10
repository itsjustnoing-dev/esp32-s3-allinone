// HW-504 joystick (2 analog axes + click), the GPIO3 button and the A / B / START / SELECT buttons.
#include "input.h"
#include "topbar.h"
#include "shot.h"
#include "devtest.h"
#include "lcd.h"
#include "ir.h"
#include "syscfg.h"
#include "board.h"
#include "touch.h"
#include "touchcore.h"
#include <stdlib.h>
#include "esp_adc/adc_oneshot.h"
#include "esp_timer.h"
#include <stdbool.h>
#include "esp_log.h"

static adc_oneshot_unit_handle_t adc;
static int joy_cx = 2048, joy_cy = 2048;   // where this stick rests (measured at the start)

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
    // the middle of this stick: not every stick rests at exactly 2048 (a stick that rests a bit to one side
    // came close to the "pushed" line, then noise made it move by itself)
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
        ESP_LOGI("input", "joystick rests at x %d, y %d (using %d, %d)", sx, sy, joy_cx, joy_cy);
    }

    gpio_config_t io = {
        .pin_bit_mask = (1ULL << PIN_JOY_SW) | (1ULL << PIN_BTN_STOP) | (1ULL << PIN_BTN_A) |
                        (1ULL << PIN_BTN_B) | (1ULL << PIN_BTN_START) | (1ULL << PIN_BTN_SELECT),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&io);
    touch_init();   // the touch screen (after lcd_init: it shares the screen wires)
}

// The stick: pushed = more than ON away from its middle, let go = back within OFF (the gap stops flickering), and
// a new direction must show up twice in a row (one noisy reading, e.g. when the speaker is loud, does nothing).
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
    x = (x + x2) / 2;
    y = (y + y2) / 2;
    int dx = x - joy_cx, dy = y - joy_cy;   // X high = left, Y low = up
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
    if (d != cand) { cand = d; return now_dir == EV_NONE ? EV_NONE : now_dir; }   // seen once: wait for a second look
    cand = EV_NONE;
    now_dir = d;
    if (d != EV_NONE && !test_keys)
        ESP_LOGI("input", "stick %s (x %d, y %d)", d == EV_UP ? "up" : d == EV_DOWN ? "down" : d == EV_LEFT ? "left" : "right", x, y);
    return d;
}

// A pushbutton with debouncing (contacts bounce for a few ms when pressed).
typedef struct { gpio_num_t pin; bool down; int64_t changed_at; } button_t;

static bool button_read(button_t *b, int64_t now)
{
    bool raw = pin_level(b->pin) == 0;
    if (raw != b->down && now - b->changed_at > 30)
    {
        b->down = raw;
        b->changed_at = now;
    }
    return b->down;
}

static input_event_t poll_media_buttons(int64_t now)
{
    // Player buttons: B (GPIO39) = play/pause, C (GPIO40) = back,
    // MODE (SELECT) = volume up, MENU (START) = volume down (both repeat while held).
    // (A = GPIO3 = next song is read in input_poll_inner.)
    static button_t btn_a = {.pin = PIN_BTN_A}, btn_b = {.pin = PIN_BTN_B},
    btn_start = {.pin = PIN_BTN_START}, btn_select = {.pin = PIN_BTN_SELECT};
    static bool a_prev, b_prev, st_prev, se_prev;
    static int64_t next_repeat;
    bool a = button_read(&btn_a, now), b = button_read(&btn_b, now);
    bool st = button_read(&btn_start, now), se = button_read(&btn_select, now);
    input_event_t ev = EV_NONE;

    shot_pair(now, st, se);   // both held = screenshot (no volume change then)
    if (shot_combo_active()) { /* both held: no volume change */ }
    else if (se != se_prev || st != st_prev)
    {
        if ((se && !se_prev) || (st && !st_prev)) { next_repeat = now + 500; ev = se && !se_prev ? EV_VOL_UP : EV_VOL_DOWN; }
    }
    else if ((se || st) && now >= next_repeat)
    {
        next_repeat = now + 150;
        ev = se ? EV_VOL_UP : EV_VOL_DOWN;
    }
    st_prev = st;
    se_prev = se;

    // B and C react as soon as they are pressed
    if (ev == EV_NONE && a != a_prev) { a_prev = a; if (a) ev = EV_PLAY; }
    if (ev == EV_NONE && b != b_prev) { b_prev = b; if (b) ev = EV_BACK; }
    return ev;
}


// The infrared remote: its buttons become the same events as the real buttons.
bool ir_raw_mode;   // true: an app reads the remote itself (ir_get), input_poll leaves it alone
static input_event_t ir_event(void)
{
    if (ir_raw_mode) return EV_NONE;
    switch (ir_action(NULL))
    {
    case IRA_UP: return EV_UP;
    case IRA_DOWN: return EV_DOWN;
    case IRA_LEFT: case IRA_PREV: return EV_LEFT;
    case IRA_RIGHT: return EV_RIGHT;
    case IRA_OK: return EV_SELECT;
    case IRA_PLAY: return EV_PLAY;
    case IRA_NEXT: return EV_NEXT;
    case IRA_PLUS: return EV_VOL_UP;
    case IRA_MINUS: return EV_VOL_DOWN;
    case IRA_BACK: return EV_BACK;
    case IRA_MENU: return EV_SELECT_LONG;
    case IRA_OPTION: return EV_STOP;
    case IRA_EXIT: return EV_EXIT;
    default: return EV_NONE;
    }
}

// ---- touch: a finger going down and up is a tap, moving it far is a swipe
static int tap_x, tap_y, cur_x, cur_y;
static bool finger, touch_used;   // touch_used: the finger is moving a slider (not a tap or swipe)

void input_tap_pos(int *x, int *y) { *x = tap_x; *y = tap_y; }
bool input_touching(int *x, int *y) { if (finger) { *x = cur_x; *y = cur_y; } return finger; }
void input_touch_used(void) { if (finger) touch_used = true; }

input_event_t input_nav(input_event_t ev)
{
    switch (ev)
    {
    case EV_TAP: return EV_SELECT;
    case EV_SWIPE_LEFT: return EV_RIGHT;
    case EV_SWIPE_RIGHT: return EV_LEFT;
    case EV_SWIPE_DOWN: return EV_BACK;
    case EV_SWIPE_UP: return EV_DOWN;
    default: return ev;
    }
}

static input_event_t poll_touch(void)
{
    static int x0, y0, reads;
    static tc_tap_t tp;   // where a tap really was: the middle of its readings (common/touchcore.h)
    int x, y, mx, my;
    // at most 100 readings a second: the touch chip shares its wires with the screen, and every reading waits
    // for the picture going to the screen (reading on every loop slowed the video down while a finger was on it)
    static int64_t next_read;
    int64_t t_now = esp_timer_get_time();
    if (t_now < next_read) return EV_NONE;
    next_read = t_now + 10000;
    if (touch_read(&x, &y))
    {
        if (!finger) { finger = true; touch_used = false; x0 = x; y0 = y; reads = 0; }
        cur_x = x; cur_y = y; reads++;
        tc_tap_feed(&tp, true, x, y, &mx, &my);
        return EV_NONE;
    }
    bool have_mid = tc_tap_feed(&tp, false, 0, 0, &mx, &my);
    if (!finger) return EV_NONE;
    finger = false;
    if (touch_used) { touch_used = false; return EV_NONE; }   // it moved a slider: not a tap or swipe
    if (reads < 2) return EV_NONE;             // one wild reading is not a touch
    int dx = cur_x - x0, dy = cur_y - y0;
    if (abs(dx) > 50 && abs(dx) > abs(dy)) return dx < 0 ? EV_SWIPE_LEFT : EV_SWIPE_RIGHT;
    if (abs(dy) > 50) return dy < 0 ? EV_SWIPE_UP : EV_SWIPE_DOWN;
    if (have_mid) { tap_x = mx; tap_y = my; }
    else { tap_x = x0; tap_y = y0; }
    return EV_TAP;
}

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
    if (sys_on(SYS_JOY))
    {
        adc_oneshot_read(adc, JOY_ADC_X, &x);
        adc_oneshot_read(adc, JOY_ADC_Y, &y);
    }
    if (y < 1000) real |= TB_UP;
    if (y > 3100) real |= TB_DOWN;
    if (x > 3100) real |= TB_LEFT;
    if (x < 1000) real |= TB_RIGHT;
    devtest_real(real);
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
    input_event_t tev = poll_touch();
    if (tev != EV_NONE) return tev;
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

    // --- A / B / START / SELECT
    input_event_t media = poll_media_buttons(now);
    if (media != EV_NONE) return media;

    // --- the infrared remote
    input_event_t irev = ir_event();
    if (irev != EV_NONE) return irev;

    // --- A (GPIO3): next song, fires when released
    static bool stop_prev = false;
    if (stop_prev && !stop) { stop_prev = stop; return EV_NEXT; }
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
