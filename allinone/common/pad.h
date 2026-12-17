// The 4x4 keypad of the ESP32-P4 board (16 keys, wired straight to 8 pins). On the old ESP32-S3 board this is empty:
// that one has loose buttons.
//
//      1  2  3  A        A = OK / play       2 4 6 8 = the arrows, 5 = click (like the joystick)
//      4  5  6  B        B = back            # = menu, held = straight to the home screen
//      7  8  9  C        C = the extra key   * = next brightness
//      *  0  #  D        D = the other extra key (options)
//
//      hold * and press 2 / 8 = volume up / down, 4 / 6 = brightness down / up (in every program)
//
// While you type a text or a number (pad_typing), the digits are digits.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "driver/gpio.h"
#include "sdkconfig.h"

#if CONFIG_IDF_TARGET_ESP32P4
#define HAVE_PAD 1
#define PAD_GPIO_MASK (1ULL << PIN_JOY_SW)        // the only real button: the click of the joystick
#else
#define HAVE_PAD 0
#define PAD_GPIO_MASK ((1ULL << PIN_JOY_SW) | (1ULL << PIN_BTN_STOP) | (1ULL << PIN_BTN_A) | (1ULL << PIN_BTN_B) | \
                       (1ULL << PIN_BTN_START) | (1ULL << PIN_BTN_SELECT))
#endif

void pad_init(void);                 // starts reading the keys in the background (safe to call more than once)
uint32_t pad_buttons(void);          // the keys as buttons: TB_* bits of devtest.h
uint32_t pad_raw(void);              // the same, also when the keypad is switched off in Settings
uint32_t pad_keys(void);             // every key that is down: bit 0..15 in the order of PAD_CHARS
bool pad_home(void);                 // true once: # was held (or the web page asked for the home screen)
void pad_typing(void);               // call it in every loop of a screen where you type: digits type now
int pad_char(void);                  // the next typed key as a character ('0'..'9', 'A'..'D', '*', '#'), 0 = none
void pad_press(char key, int ms);    // press a key from the program (the web page, the USB test mode)
#define PAD_CHARS "123A456B789C*0#D"
#define PAD_KEY_C (1u << 11)         // in pad_keys()

// gpio_get_level for a real pin; the buttons that are keys now always read "not pressed" here
static inline int pad_level(gpio_num_t p) { return (int)p >= 200 ? 1 : gpio_get_level(p); }

// Typing letters with the digits, like on an old phone: press 2 twice = b. pad_t9 gives the letter for a key and
// *replace = true when it takes the place of the last one (pressed again within a second). 0 = not a letter key.
char pad_t9(int key, bool upper, bool *replace);

// the brightness sign: 0..100 while it should show, -1 = don't show it (topbar.c draws it)
int pad_bright_show(void);
int pad_volume_show(void);           // the same for the volume
bool pad_star(void);                 // a program that calls this in its loop gets the * key itself: true once per press
