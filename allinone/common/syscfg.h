// System settings (made in Boot Manager > Settings), shared by every program on the device.
// Stored in the chip's flash (NVS namespace "sys"), so they survive restarts and app switches.
//
// Locked yourself out (switched off the joystick, buttons and touch)? Two ways back:
//   - hold B + C (GPIO39 + GPIO40) while the device starts (or while pressing the RST/EN button), or
//   - in the Boot Manager, press the A button (GPIO3) 5 times fast.
// Both work no matter what is switched off, and turn every module back on.
#pragma once
#include <stdbool.h>
#include "sdkconfig.h"

// what to call the board + its wires on the screen
#if CONFIG_IDF_TARGET_ESP32P4
#define BOARD_NAME "ESP32-P4"
#define BOARD_MHZ  "400 MHz"
#define TXT_MPU_PINS "MPU6050: SDA = GPIO7, SCL = GPIO8, 3V3, GND"
#define TXT_DHT_PIN  "GPIO 36"
#define TXT_SOUND_CHECK "the speaker plug on the board,"
#define TXT_A_BUTTON "A button (GPIO24)"
#else
#define BOARD_NAME "ESP32-S3"
#define BOARD_MHZ  "240 MHz"
#define TXT_MPU_PINS "MPU6050: SDA = GPIO38, SCL = GPIO48, 3V3, GND"
#define TXT_DHT_PIN  "GPIO 47"
#define TXT_SOUND_CHECK "the ES7148 wires (7, 4, 5, 6),"
#define TXT_A_BUTTON "A button (GPIO3)"
#endif

typedef enum {
    // modules: 1 = on (default), 0 = off
    SYS_TOUCH = 0,     // touch screen
    SYS_JOY,           // joystick (stick + click)
    SYS_BTNS,          // buttons A, B, START, SELECT
    SYS_STOP,          // the GPIO3 button
    SYS_UNUSED4,       // (was the IR remote; kept so the saved settings keep their numbers)
    SYS_MPU,           // motion sensor (tilt / shake)
    SYS_DHT,           // temperature sensor (DHT11)
    SYS_SOUND,         // speaker (sound effects in games / apps)
    SYS_CAM,           // the camera board on the link wires (off = try an old SD module)
    SYS_WIFI,          // WiFi (weather, AI assistant)
    // other options
    SYS_LINK_SPEED,    // 0 = 8, 1 = 20, 2 = 26.7 (default), 3 = 40 MHz
    SYS_AUTOSTART,     // 0 = off, otherwise which app (Boot Manager list number + 1)
    SYS_AUTODELAY,     // seconds before the automatic start
    SYS_THEME,         // the accent color of every program (see theme.h, sys_theme_name)
    SYS_CLOCK24,       // 1 = 24 hour clock
    SYS_STATUSBAR,     // what the Boot Manager status bar shows: 0 everything, 1 only the clock
    SYS_VOLUME,        // start volume of the Media Player 0..100 (-1 = keep the last one)
    SYS_TOPBAR,        // the top bar (timer / clock / music): 0 only when something runs, 1 always, 2 off
    SYS_LOOK,          // how the device looks: 0 classic, 1 phone (tall), 2 phone turned the other way, 3 PC
    SYS_MODE,          // 0 = Dark mode, 1 = Light mode (see theme.h)
    SYS_SPLASH,        // 1 = the start-up screen (logo + loading) after power-on, 0 = straight to the home screen
    SYS_BOOTSOUND,     // 1 = a little tune with the start-up screen
    SYS_NAVBAR,        // the phone buttons at the bottom (back, home, recent apps): 0 off, 1 always, 2 pop up (tap the bottom edge)
    SYS_BIGTOUCH,      // 1 = touch helps you: a tap next to a button still hits it
    SYS_COUNT
} sys_id_t;

int sys_get(sys_id_t id);
void sys_set(sys_id_t id, int value);
static inline bool sys_on(sys_id_t id) { return sys_get(id) != 0; }
void sys_reset(void);                  // everything back to the defaults (all modules on)
int sys_default(sys_id_t id);
int sys_link_hz(void);                 // the wire speed in Hz from SYS_LINK_SPEED
void sys_board_led_off(void);
// the 4 sound wires (ES7148): softer signal edges = no "ringing" on long breadboard wires (ringing = pops)
void sys_i2s_soft_pins(int mck, int bck, int ws, int dout);          // the colored LED on the ESP board off (done once when settings load)

// Theme colors (24-bit RGB): accent and a darker version
unsigned sys_theme_rgb(int theme);
#define SYS_THEMES 8
extern const char *const sys_theme_name[SYS_THEMES];

// A joystick that isn't connected gives random values (the menus would scroll by themselves): every reading goes
// through here, and counts as "in the middle" until a real stick was seen resting in the middle.
int sys_joy_guard(bool y_axis, int v);
void sys_joy_pull(bool on);             // true = loose wires read "all the way", to find out if there is a stick
void sys_joy_seen(void);               // measured at the start: there is one
