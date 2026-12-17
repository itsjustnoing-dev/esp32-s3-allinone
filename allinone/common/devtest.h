#pragma once
// Test mode over the USB cable (the serial monitor), the same in every app:
//  - the PC can "press buttons": letters, or a button code like "#0104" + space
//  - every change of the real buttons is written to the log as a code: "buttons #0104"
//  - "!" sends a small picture of the screen (160x120), "$" the full screen (320x240)
//
// Button codes (the same bits as retro-go, so a code means the same button in every app):
//   0001 up     0002 right   0004 down    0008 left      (joystick)
//   0010 SELECT button (GPIO42)   0040 START button (GPIO41)
//   0100 GPIO3 button   0200 B button (GPIO40)   0400 joystick click   0800 A button (GPIO39)
// Letters: u r d l = joystick, a = GPIO3, b = B, x = click, y = A, m = START, s = SELECT, o = 0080
//          small letter = tap (150 ms), CAPITAL = hold 1 second
#include <stdint.h>
#include <stdbool.h>

#define TB_UP     0x0001
#define TB_RIGHT  0x0002
#define TB_DOWN   0x0004
#define TB_LEFT   0x0008
#define TB_SELECT 0x0010
#define TB_START  0x0040
#define TB_OPTION 0x0080
#define TB_STOP   0x0100   // GPIO3
#define TB_B      0x0200
#define TB_CLICK  0x0400
#define TB_A      0x0800

// The picture "!" sends: w x h pixels of RGB565 (swapped = bytes in SPI order, like our framebuffers)
void devtest_set_screen(const uint16_t *pixels, int w, int h, bool swapped);

// Reads the serial port (call often). Returns the test buttons held right now.
uint32_t devtest_keys(void);

// Tell it the real buttons (same bits); a change is written to the log as a code.
void devtest_real(uint32_t buttons);

// true once the PC sent something (then e.g. DOOM starts keeping a copy of the screen for "!")
bool devtest_active(void);

// "@x,y<enter>" from the PC = a finger on the screen there. true while it is down.
bool devtest_touch(int *x, int *y);
void devtest_finger(int x, int y, int x2, int y2, int ms);   // the same from the program (the web page)
// "^5" from the PC = key 5 of the keypad

// "Listen": the app passes every block of sound it sends to the speaker (16-bit stereo).
// After "%" from the PC the next 2 seconds are recorded and sent to the PC (mono, half the rate).
void devtest_audio(const int16_t *stereo, int frames, int rate);
