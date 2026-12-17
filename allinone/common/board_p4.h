// Pin map of the Waveshare ESP32-P4-NANO (the new main board). board.h of every program uses this one when it is
// built for the ESP32-P4. Checked against Waveshare's schematic and the chip's datasheet (2026-12-13).
//
// The wiring list is in pinning_p4.txt. Pins with a second job on the board itself:
//   7 + 8    the sound chip's I2C wires  -> also keypad columns 1 and 2 (shared: see pad.c)
//   0 + 1    the little clock crystal    -> also keypad column 4 and row 4 (nothing uses the crystal)
//   6        the WiFi chip's GPIO2       -> also keypad row 3
//   54       the WiFi chip's reset: NOT free.   9..13 + 53 sound.   37 + 38 USB cable.   45 SD power.
// GPIO46/47/48 get their 3.3 V from the SD card's power line: p4_board_init() switches that on first.
#pragma once
#include "driver/gpio.h"
gpio_num_t p4_cs_pin(void);      // common/p4_pins.c

// ILI9341 screen (SPI2)
#define PIN_LCD_SCK     GPIO_NUM_5
#define PIN_LCD_MOSI    GPIO_NUM_4
#define PIN_LCD_MISO    GPIO_NUM_23
// CS belongs on GPIO24. On GPIO22 (its neighbor, easy to mix up) it works too: the program measures at every start
// which of the two has the wire (p4_pins.c), and column 3 of the keypad is then the other one.
#define PIN_LCD_CS      p4_cs_pin()
#define PIN_LCD_DC      GPIO_NUM_32
#define PIN_LCD_RST     GPIO_NUM_33
#define LCD_SPI_HZ      (40 * 1000 * 1000)  // 80 MHz glitches on this panel
#define PIN_LCD_LED     GPIO_NUM_47         // the light behind the screen: dimmed with PWM (SYS_BRIGHT)

// XPT2046 touch: shares SCK / MOSI / MISO with the screen
#define PIN_TOUCH_CS    GPIO_NUM_27

// sound: the ES8311 chip + amplifier on the board
#define PIN_I2S_MCLK    GPIO_NUM_13
#define PIN_I2S_BCLK    GPIO_NUM_12
#define PIN_I2S_LRCK    GPIO_NUM_10
#define PIN_I2S_DOUT    GPIO_NUM_9
#define PIN_I2S_DIN     GPIO_NUM_11         // the microphone
#define PIN_AMP_ON      GPIO_NUM_53

// I2C: the sound chip (shared with the keypad: take p4_i2c_take() around every transfer)
#define PIN_I2C_SDA     GPIO_NUM_7
#define PIN_I2C_SCL     GPIO_NUM_8

// joystick: VRx = GPIO20 (ADC1 ch4), VRy = GPIO21 (ADC1 ch5)
#define JOY_ADC_X       ADC_CHANNEL_4
#define JOY_ADC_Y       ADC_CHANNEL_5
#define PIN_JOY_SW      GPIO_NUM_26

// the buttons of the programs are keys of the 4x4 keypad now (pad.c): these are not real pins
#define PIN_BTN_A       ((gpio_num_t)200)   // "A": OK / play
#define PIN_BTN_B       ((gpio_num_t)201)   // "B": back
#define PIN_BTN_STOP    ((gpio_num_t)202)   // "C"
#define PIN_BTN_SELECT  ((gpio_num_t)203)   // "D"
#define PIN_BTN_START   ((gpio_num_t)204)   // "#": menu

// the ESP32-S3-CAM board: 2 wires + GND (+ 5V)
#define PIN_CAM_TX      GPIO_NUM_2          // -> GPIO21 of the camera board
#define PIN_CAM_RX      GPIO_NUM_3          // <- GPIO47 of the camera board
#define CAM_BAUD        3000000

#define SCREEN_W 320
#define SCREEN_H 240
#define SD_MOUNT  "/sd"
#define SONGS_DIR "/sd/songs"
