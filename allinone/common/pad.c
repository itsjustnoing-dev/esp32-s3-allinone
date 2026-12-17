// The 4x4 keypad: see pad.h.
//
// How it is read: the 4 rows are pulled low one at a time; a pressed key then pulls its column low too.
// Columns 1 and 2 share their wires with the sound chip (I2C, GPIO7 / 8). That works because
//   - the rows let go of their wire between two looks (a held key then connects nothing that matters),
//   - the keypad waits while the program talks to the sound chip (p4_i2c_take),
//   - what the sound chip sees of a key press is an empty "start" or a single clock tick, never its own address.
#include "pad.h"
#include "devtest.h"
#include "syscfg.h"
#include <string.h>
#if HAVE_PAD
#include "board_p4.h"
#include "p4.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"

static gpio_num_t rows[4] = {GPIO_NUM_25, GPIO_NUM_36, GPIO_NUM_6, GPIO_NUM_1};
static gpio_num_t cols[4] = {GPIO_NUM_7, GPIO_NUM_8, GPIO_NUM_22, GPIO_NUM_0};
static volatile uint32_t now_keys;                 // steady keys of the keypad + keys pressed by the program
static volatile int64_t typing_until, menu_until;
static volatile bool home_flag;
static QueueHandle_t chars;
static volatile uint32_t soft_keys;
static volatile int64_t soft_until;
static volatile int64_t bright_until, volume_until, star_until;
static volatile bool star_flag, shift;          // shift: * is held, 2 4 6 8 are volume and brightness now

#define K(c) (1u << (strchr(PAD_CHARS, c) - PAD_CHARS))
enum { I_STAR = 12, I_HASH = 14, I_D = 15 };

static int64_t ms(void) { return esp_timer_get_time() / 1000; }
static bool typing(void) { return ms() < typing_until; }

static uint32_t scan(uint32_t before)
{
    if (!p4_i2c_take(0)) return before;            // the program talks to the sound chip now: look again later
    uint32_t k = 0;
    for (int r = 0; r < 4; r++)
    {
        gpio_set_level(rows[r], 0);
        esp_rom_delay_us(6);
        for (int c = 0; c < 4; c++) if (!gpio_get_level(cols[c])) k |= 1u << (r * 4 + c);
        gpio_set_level(rows[r], 1);                // (open drain: 1 = let go)
        esp_rom_delay_us(10);
    }
    p4_i2c_give();
    return k;
}

static void next_brightness(void)
{
    static const uint8_t step[5] = {10, 25, 45, 70, 100};
    int b = sys_get(SYS_BRIGHT), i = 0;
    while (i < 5 && step[i] <= b) i++;
    b = step[i % 5];
    sys_set_soon(SYS_BRIGHT, b);
    sys_backlight();
    bright_until = ms() + 1300;
}
int pad_bright_show(void) { return ms() < bright_until ? sys_get(SYS_BRIGHT) : -1; }

int pad_volume_show(void) { return ms() < volume_until ? sys_volume() : -1; }
bool pad_star(void)
{
    star_until = ms() + 400;
    if (!star_flag) return false;
    star_flag = false;
    return true;
}

#define SHIFT_KEYS (K('2') | K('8') | K('4') | K('6'))
static void shift_key(uint32_t k)
{
    if (k & (K('2') | K('8')))
    {
        sys_volume_set(sys_volume() + (k & K('2') ? 5 : -5));
        volume_until = ms() + 1300;
        bright_until = 0;
    }
    else if (k & (K('4') | K('6')))
    {
        int b = sys_get(SYS_BRIGHT) + (k & K('6') ? 10 : -10);
        sys_set_soon(SYS_BRIGHT, b < 10 ? 10 : b > 100 ? 100 : b);
        sys_backlight();
        bright_until = ms() + 1300;
        volume_until = 0;
    }
}

static void pad_task(void *arg)
{
    uint32_t seen = 0, steady = 0, last = 0;
    int64_t hash_at = 0;
    bool hash_used = false, star_used = false;
    int64_t shift_at = 0;
    while (1)
    {
        vTaskDelay(pdMS_TO_TICKS(5));
        int64_t t = ms();
        uint32_t k = scan(seen);
        if (k == seen) steady = k;                 // the same twice in a row: no bouncing
        seen = k;
        uint32_t all = steady | (t < soft_until ? soft_keys : 0);
        uint32_t down = all & ~last;
        // # : the menu when you let go, the home screen when you hold it. (# + D together = screenshot)
        if (down & (1u << I_HASH)) { hash_at = t; hash_used = false; }
        if ((all & (1u << I_HASH)) && (all & (1u << I_D))) hash_used = true;
        if ((all & (1u << I_HASH)) && !hash_used && t - hash_at > 800) { hash_used = true; home_flag = true; }
        if ((last & ~all & (1u << I_HASH)) && !hash_used) menu_until = t + 120;
        // * : a short press = the next brightness; held = shift for the volume and the brightness
        if (down & (1u << I_STAR)) star_used = typing();
        if ((all & (1u << I_STAR)) && !typing())
        {
            shift = true;
            uint32_t k2 = down & SHIFT_KEYS;
            if (k2) shift_at = t + 450;
            else if ((all & SHIFT_KEYS) && t > shift_at) { k2 = all & SHIFT_KEYS; shift_at = t + 130; }   // held: it goes on
            if (k2) { star_used = true; shift_key(k2); }
        }
        else if (shift && !(all & SHIFT_KEYS)) shift = false;
        if ((last & ~all & (1u << I_STAR)) && !star_used)
        {
            if (t < star_until) star_flag = true;
            else next_brightness();
        }
        for (int i = 0; i < 16; i++)
            if ((down & (1u << i)) && !(shift && (SHIFT_KEYS & (1u << i)))) { char c = PAD_CHARS[i]; xQueueSend(chars, &c, 0); }
        last = all;
        now_keys = all;
    }
}

void pad_init(void)
{
    if (chars) return;
    chars = xQueueCreate(12, 1);
    p4_i2c();                                      // first the I2C bus: it sets up GPIO7 and 8
    if (p4_cs_pin() == 22) cols[2] = GPIO_NUM_24;  // (the wires of the screen's CS and of column 3 are swapped: fine)
    gpio_config_t c = {.mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE};
    c.pin_bit_mask = (1ULL << cols[2]) | (1ULL << cols[3]);
    gpio_config(&c);
    for (int r = 0; r < 4; r++) gpio_set_level(rows[r], 1);
    c.pin_bit_mask = 0;
    for (int r = 0; r < 4; r++) c.pin_bit_mask |= 1ULL << rows[r];
    c.mode = GPIO_MODE_INPUT_OUTPUT_OD;
    gpio_config(&c);
    xTaskCreatePinnedToCore(pad_task, "pad", 3072, NULL, 6, NULL, 0);
}

void pad_press(char key, int hold)
{
    const char *p = key ? strchr(PAD_CHARS, key) : NULL;
    if (!p) return;
    soft_keys = 1u << (p - PAD_CHARS);
    soft_until = ms() + hold;
}

uint32_t pad_keys(void) { return now_keys; }
void pad_typing(void)
{
    if (!typing() && chars) xQueueReset(chars);    // keys from before this screen don't count
    typing_until = ms() + 400;
}
int pad_char(void)
{
    char c = 0;
    if (!chars || !sys_on(SYS_BTNS) || xQueueReceive(chars, &c, 0) != pdTRUE) return 0;
    return c;
}
bool pad_home(void)
{
    if (!home_flag) return false;
    home_flag = false;
    return true;
}

uint32_t pad_raw(void)
{
    uint32_t k = now_keys, b = 0;
    if (k & K('A')) b |= TB_A;
    if (k & K('B')) b |= TB_B;
    if (k & K('C')) b |= TB_STOP;
    if (k & K('D')) b |= TB_SELECT;
    if (ms() < menu_until || ((k & K('#')) && (k & K('D')))) b |= TB_START;
    if (!typing() && !shift)
    {
        if (k & K('2')) b |= TB_UP;
        if (k & K('8')) b |= TB_DOWN;
        if (k & K('4')) b |= TB_LEFT;
        if (k & K('6')) b |= TB_RIGHT;
        if (k & K('5')) b |= TB_CLICK;
    }
    return b;
}
uint32_t pad_buttons(void) { return sys_on(SYS_BTNS) ? pad_raw() : 0; }

#else   // ---------------------------------------------------------------- the old board: no keypad
void pad_init(void) {}
uint32_t pad_buttons(void) { return 0; }
uint32_t pad_raw(void) { return 0; }
uint32_t pad_keys(void) { return 0; }
bool pad_home(void) { return false; }
void pad_typing(void) {}
int pad_char(void) { return 0; }
void pad_press(char key, int ms) { (void)key; (void)ms; }
int pad_bright_show(void) { return -1; }
int pad_volume_show(void) { return -1; }
bool pad_star(void) { return false; }
#endif

#include "esp_timer.h"
char pad_t9(int key, bool upper, bool *replace)
{
    static const char *const L[10] = {" 0", ".,?!'-:/@1", "abc2", "def3", "ghi4", "jkl5", "mno6", "pqrs7", "tuv8", "wxyz9"};
    static int last_key, idx;
    static int64_t last_at;
    int64_t t = esp_timer_get_time() / 1000;
    *replace = false;
    if (key < '0' || key > '9') { last_key = 0; return 0; }
    const char *l = L[key - '0'];
    if (key == last_key && t - last_at < 1000) { idx = (idx + 1) % (int)strlen(l); *replace = true; }
    else idx = 0;
    last_key = key;
    last_at = t;
    char c = l[idx];
    return upper && c >= 'a' && c <= 'z' ? c - 32 : c;
}
