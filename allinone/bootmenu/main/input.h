#pragma once
#include <stdbool.h>

typedef enum {
    EV_NONE = 0,
    EV_UP, EV_DOWN, EV_LEFT, EV_RIGHT,   // joystick (repeats while held, gets faster)
    EV_SELECT,                           // joystick click
    EV_SELECT_LONG,                      // joystick click held ~0.7 s
    EV_STOP,                             // GPIO3 button (on release)
    EV_EXIT,                             // GPIO3 + joystick click held 1 s = back to boot manager
    EV_OPTION,                           // SELECT button
} input_event_t;

void input_init(void);
input_event_t input_poll(void);          // call every ~10 ms
// raw buttons, ignoring the Settings (for the "I locked myself out" rescue)
bool input_raw_ab(void);                 // A and B both held
bool input_raw_stop(void);               // GPIO3 held
// for the hardware tests (Settings > Tests): ignore the Settings switches, include the PC's test buttons
#include <stdint.h>
uint32_t input_buttons_raw(void);        // TB_* bits from common/devtest.h
void input_joy_raw(int *x, int *y);      // 0..4095, about 2048 in the middle (Y low = up, X high = left)
