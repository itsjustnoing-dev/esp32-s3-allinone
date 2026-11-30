// NEC infrared decoder. The receiver's DATA pin is HIGH when nothing comes in and goes LOW while
// it sees the remote's light. One button press:
//   9 ms LOW + 4.5 ms HIGH (start), then 32 bits: 0.56 ms LOW + 0.56 ms HIGH = 0, 0.56 ms LOW + 1.69 ms HIGH = 1
// While the button is held the remote sends a short "repeat": 9 ms LOW + 2.25 ms HIGH, every 108 ms.
// We time every edge in an interrupt and build the 32-bit code (first bit = highest, like the Freenove table).
#include "ir.h"
#include "syscfg.h"
#include "driver/gpio.h"
#include "esp_timer.h"
#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

static QueueHandle_t q;
static volatile int64_t last_edge, last_signal;
static volatile uint32_t code, last_code;
static volatile int nbits, state;          // 0 idle, 1 got the 9 ms start, 2 reading bits
static bool started;

typedef struct { uint32_t code; bool repeat; } ir_msg_t;

static const struct { uint32_t code; ir_key_t key; const char *name; } keys[] = {
    {0xFFA25D, IR_POWER, "POWER"}, {0xFFE21D, IR_MENU, "MENU"}, {0xFF22DD, IR_TEST, "TEST"},
    {0xFF02FD, IR_PLUS, "+"}, {0xFFC23D, IR_BACK, "BACK"}, {0xFFE01F, IR_PREV, "PREV"},
    {0xFFA857, IR_PLAY, "PLAY"}, {0xFF906F, IR_NEXT, "NEXT"}, {0xFF6897, IR_0, "0"},
    {0xFF9867, IR_MINUS, "-"}, {0xFFB04F, IR_C, "C"}, {0xFF30CF, IR_1, "1"},
    {0xFF18E7, IR_2, "2"}, {0xFF7A85, IR_3, "3"}, {0xFF10EF, IR_4, "4"},
    {0xFF38C7, IR_5, "5"}, {0xFF5AA5, IR_6, "6"}, {0xFF42BD, IR_7, "7"},
    {0xFF4AB5, IR_8, "8"}, {0xFF52AD, IR_9, "9"},
};
#define NKEYS (int)(sizeof(keys) / sizeof(keys[0]))

static ir_key_t lookup(uint32_t c)
{
    c &= 0xFFFFFF;
    for (int i = 0; i < NKEYS; i++) if (keys[i].code == c) return keys[i].key;
    return IR_UNKNOWN;
}

const char *ir_name(ir_key_t k)
{
    for (int i = 0; i < NKEYS; i++) if (keys[i].key == k) return keys[i].name;
    return k == IR_NONE ? "" : "?";
}

static void IRAM_ATTR edge(void *arg)
{
    int64_t now = esp_timer_get_time();
    uint32_t dur = (uint32_t)(now - last_edge);
    last_edge = now;
    int level = gpio_get_level(IR_PIN);
    BaseType_t woke = pdFALSE;
    if (level == 1)
    {
        // a LOW part just ended
        if (dur > 7500 && dur < 10500) state = 1;
        else if (state == 2 && (dur < 300 || dur > 900)) state = 0;
    }
    else
    {
        // a HIGH part just ended
        if (state == 1)
        {
            if (dur > 3800 && dur < 5200) { state = 2; nbits = 0; code = 0; }
            else if (dur > 1800 && dur < 2700)
            {
                // "still held"
                state = 0;
                if (now - last_signal < 250000 && last_code)
                {
                    ir_msg_t m = {last_code, true};
                    xQueueSendFromISR(q, &m, &woke);
                    last_signal = now;
                }
            }
            else state = 0;
        }
        else if (state == 2)
        {
            if (dur > 300 && dur < 900) code <<= 1;
            else if (dur > 1300 && dur < 2100) code = code << 1 | 1;
            else { state = 0; return; }
            if (++nbits == 32)
            {
                state = 0;
                last_code = code;
                last_signal = now;
                ir_msg_t m = {code, false};
                xQueueSendFromISR(q, &m, &woke);
            }
        }
    }
    if (woke) portYIELD_FROM_ISR();
}

bool ir_init(void)
{
    if (started) return true;
    if (!sys_on(SYS_IR)) return false;   // switched off in Settings
    q = xQueueCreate(16, sizeof(ir_msg_t));
    if (!q) return false;
    gpio_config_t c = {
        .pin_bit_mask = 1ULL << IR_PIN,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .intr_type = GPIO_INTR_ANYEDGE,
    };
    gpio_config(&c);
    esp_err_t e = gpio_install_isr_service(0);
    if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) return false;   // (already installed is fine)
    gpio_isr_handler_add(IR_PIN, edge, NULL);
    started = true;
    return true;
}

ir_key_t ir_get(bool *repeat)
{
    if (!started) return IR_NONE;
    ir_msg_t m;
    if (!xQueueReceive(q, &m, 0)) return IR_NONE;
    if (repeat) *repeat = m.repeat;
    ir_key_t k = lookup(m.code);
    return k;
}

ir_key_t ir_held(void)
{
    if (!started) return IR_NONE;
    if (esp_timer_get_time() - last_signal > 160000) return IR_NONE;   // no signal for a while = let go
    return lookup(last_code);
}

uint32_t ir_last_code(void) { return last_code & 0xFFFFFF ? last_code : 0; }

// Buttons as "actions" for the menus. Arrows (2 4 6 8), + - PREV NEXT repeat while held
// (after a short wait), the other buttons only fire once per press.
ir_action_t ir_action(ir_key_t *key_out)
{
    static int64_t pressed_at;
    bool rep = false;
    ir_key_t k = ir_get(&rep);
    if (key_out) *key_out = k;
    if (k == IR_NONE || k == IR_UNKNOWN) return IRA_NONE;
    int64_t now = esp_timer_get_time();
    bool repeats = k == IR_2 || k == IR_4 || k == IR_6 || k == IR_8 || k == IR_PLUS || k == IR_MINUS || k == IR_PREV || k == IR_NEXT;
    if (!rep) pressed_at = now;
    else if (!repeats || now - pressed_at < 380000) return IRA_NONE;
    switch (k)
    {
    case IR_2: return IRA_UP;
    case IR_8: return IRA_DOWN;
    case IR_4: return IRA_LEFT;
    case IR_6: return IRA_RIGHT;
    case IR_5: return IRA_OK;
    case IR_PLAY: return IRA_PLAY;
    case IR_PREV: return IRA_PREV;
    case IR_NEXT: return IRA_NEXT;
    case IR_PLUS: return IRA_PLUS;
    case IR_MINUS: return IRA_MINUS;
    case IR_BACK: case IR_C: return IRA_BACK;
    case IR_MENU: return IRA_MENU;
    case IR_TEST: return IRA_OPTION;
    case IR_POWER: return IRA_EXIT;
    default: return IRA_NONE;
    }
}
