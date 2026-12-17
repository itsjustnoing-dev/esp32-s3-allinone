#pragma once

typedef enum {
    EV_NONE = 0,
    EV_UP, EV_DOWN, EV_LEFT, EV_RIGHT,   // joystick (repeats while held, gets faster)
    EV_SELECT,                           // joystick click
    EV_SELECT_LONG,                      // joystick click held ~0.7 s
    EV_STOP,                             // GPIO3 button (on release)
    EV_EXIT,                             // GPIO3 + joystick click held 1 s = back to boot manager
    EV_OPTION,                           // SELECT button
    EV_START,                            // START button
    EV_C,                                // the key C of the keypad (get_input makes EV_STOP of it: see key_c_own)
    EV_TAP,                              // a finger tapped the screen (where: tap_x, tap_y in touch.h)
} input_event_t;

void input_init(void);
input_event_t input_poll(void);          // call every ~10 ms
input_event_t input_dir_now(void);       // where the stick points right now (EV_NONE = middle)


