#pragma once

typedef enum {
    EV_NONE = 0,
    EV_UP, EV_DOWN, EV_LEFT, EV_RIGHT,   // joystick (repeats while held, gets faster)
    EV_SELECT,                           // joystick click
    EV_SELECT_LONG,                      // joystick click held ~0.7 s
    EV_STOP,                             // GPIO3 button (on release)
    EV_EXIT,                             // GPIO3 + joystick click held 1 s = back to boot manager
    EV_PLAY,                             // A button: play / pause
    EV_BACK,                             // B button: back
    EV_NEXT,                             // START button: next song (on release)
    EV_VOL_UP,                           // SELECT button (repeats while held)
    EV_VOL_DOWN,                         // SELECT + START together (repeats while held)
    EV_TAP,                              // touch: a short tap (where: input_tap_pos)
    EV_SWIPE_LEFT, EV_SWIPE_RIGHT,       // touch: a swipe
    EV_SWIPE_UP, EV_SWIPE_DOWN,
} input_event_t;

void input_init(void);
input_event_t input_poll(void);          // call every ~10 ms
#include <stdbool.h>
void input_tap_pos(int *x, int *y);      // where the last EV_TAP was
bool input_touching(int *x, int *y);     // a finger on the screen right now (for sliders)
// for screens that only know the joystick: tap = click, swipe left = right (next), swipe right = left,
// swipe down = back, swipe up = down
input_event_t input_nav(input_event_t ev);
