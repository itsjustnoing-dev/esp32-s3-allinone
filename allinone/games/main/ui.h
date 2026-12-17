// Buttons on the screen that work with the joystick (move a focus around) and with touch (tap).
#pragma once
#include "games.h"

#define UI_MAX 200

typedef struct { int16_t x, y, w, h; int id; } ui_btn_t;
typedef struct { ui_btn_t b[UI_MAX]; int n, focus; } ui_t;

void ui_clear(ui_t *u);                                   // forget the buttons (keeps the focus number)
void ui_add(ui_t *u, int x, int y, int w, int h, int id);
int ui_focus_id(const ui_t *u);                           // id of the focused button (-1 = none)
void ui_focus(ui_t *u, int id);                           // move the focus to that id
bool ui_nav(ui_t *u, input_event_t dir);                  // joystick direction: move to the nearest button that way
int ui_hit(const ui_t *u, int x, int y);                  // id of the button at a screen point (-1 = none)
void ui_focus_frame(const ui_t *u, uint16_t color);       // draw a frame around the focused button

// A question box over the current screen with up to 3 answers. Returns 0..n-1, or -1 for B.
int ui_ask(const char *q, const char *q2, const char **answers, int n);
void ui_message(const char *a, const char *b, uint16_t col);   // a box with 1-2 lines (doesn't wait)
// Type one line with an on-screen keyboard (joystick or touch). buf keeps what is typed. false = cancelled.
//   the digits of the keypad = letters (2 2 = b), B = delete (empty: cancel), * or D = shift, # = OK, stick + click = a key
bool ui_type(const char *title, char *buf, int max);
extern bool ui_type_math;                                 // true: the emoji page has math keys (t x y >> & | ^ ...)
