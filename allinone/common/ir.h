// Infrared remote (the little black receiver + the 21-button remote from the Freenove kit).
// Receiver pins, looking at the dome: DATA -> GPIO17, GND -> GND, VCC -> 3V3.
// Shared by the Boot Manager, Games/Studio, Station and Media Player.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define IR_PIN 17

typedef enum {
    IR_NONE = 0,
    IR_POWER, IR_MENU, IR_TEST, IR_PLUS, IR_BACK, IR_PREV, IR_PLAY, IR_NEXT, IR_MINUS, IR_C,
    IR_0, IR_1, IR_2, IR_3, IR_4, IR_5, IR_6, IR_7, IR_8, IR_9,
    IR_UNKNOWN,          // a signal from some other remote
    IR_KEY_COUNT
} ir_key_t;

bool ir_init(void);                    // start listening (safe to call more than once)
ir_key_t ir_get(bool *repeat);         // next button signal (IR_NONE = nothing); repeat = "still held"
ir_key_t ir_held(void);                // the button held down right now (IR_NONE = none)
uint32_t ir_last_code(void);           // the last raw code, e.g. 0xFFA25D
const char *ir_name(ir_key_t k);       // "PLAY", "5" ...

// The remote as menu controls:  2 4 6 8 = arrows, 5 = OK, PLAY, PREV, NEXT, + -, BACK / C = back,
// MENU = menu / pause, TEST = option, POWER = back to the Boot Manager.
typedef enum {
    IRA_NONE = 0, IRA_UP, IRA_DOWN, IRA_LEFT, IRA_RIGHT, IRA_OK, IRA_PLAY, IRA_PREV, IRA_NEXT,
    IRA_PLUS, IRA_MINUS, IRA_BACK, IRA_MENU, IRA_OPTION, IRA_EXIT
} ir_action_t;
ir_action_t ir_action(ir_key_t *key_out);   // key_out (may be NULL) = the button itself
