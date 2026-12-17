#pragma once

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

// Games: where the stick points right now (EV_NONE when centered), and raw button states
input_event_t input_dir_now(void);
int input_stick_x(void);                 // -100 (left) .. 100 (right); tilting works too (motion sensor)
int input_stick_y(void);                 // -100 (up) .. 100 (down), joystick only
#include <stdbool.h>
bool input_fire_held(void);              // GPIO3 or B button down
int input_joy_x(void);                   // like input_stick_x but never uses tilting
bool input_click_held(void);
// one button on its own (2-player games): true while it is held down
enum { BTN_GPIO3 = 0, BTN_A, BTN_B, BTN_START, BTN_SELECT, BTN_CLICK };
bool input_btn(int b);
#include "driver/gpio.h"
bool input_pin(gpio_num_t p);             // the same with the name of the button (PIN_BTN_A ...): keypad, stick click and the PC's test buttons
extern bool tilt_steer;                  // true: input_stick_x() also follows tilting (set by control_choose)             // joystick click or A button down
