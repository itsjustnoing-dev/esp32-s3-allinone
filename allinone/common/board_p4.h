// Pin map of the Waveshare ESP32-P4-NANO (the new main board). board.h of every program uses this one when it is
// built for the ESP32-P4. Checked against Waveshare's schematic and the chip's datasheet (2026-12-13).
//
// Already used on the board itself (never wire anything to these): 6 + 54 (WiFi chip), 7 + 8 (I2C: sound chip, the
// motion sensor may share it), 9..13 + 53 (sound), 0 + 1 (clock crystal), 37 + 38 (USB cable), 45 (SD power).
// GPIO46/47/48 get their 3.3 V from the SD card's power line: p4_board_init() switches that on first.
#pragma once
#include "driver/gpio.h"
gpio_num_t p4_cs_pin(void);      // common/p4_pins.c
gpio_num_t p4_a_pin(void);

// ILI9341 screen (SPI2)
#define PIN_LCD_SCK     GPIO_NUM_5
#define PIN_LCD_MOSI    GPIO_NUM_4
#define PIN_LCD_MISO    GPIO_NUM_23
// CS may be on GPIO24 or GPIO22 (neighbors on the board, easy to mix up): the program measures at every start which of
// the two has the wire (p4_pins.c). Button A is the other one.
#define PIN_LCD_CS      p4_cs_pin()
#define PIN_LCD_DC      GPIO_NUM_32
#define PIN_LCD_RST     GPIO_NUM_33
#define LCD_SPI_HZ      (40 * 1000 * 1000)  // 80 MHz glitches on this panel
#define LCD_MADCTL      0x68                // landscape

// XPT2046 touch: shares SCK / MOSI / MISO with the screen
#define PIN_TOUCH_CS    GPIO_NUM_27

// sound: the ES8311 chip + amplifier on the board
#define PIN_I2S_MCLK    GPIO_NUM_13
#define PIN_I2S_BCLK    GPIO_NUM_12
#define PIN_I2S_LRCK    GPIO_NUM_10
#define PIN_I2S_DOUT    GPIO_NUM_9
#define PIN_I2S_DIN     GPIO_NUM_11         // the microphone
#define PIN_AMP_ON      GPIO_NUM_53

// I2C: the sound chip is on it, and the MPU6050 motion sensor can be wired to it too
#define PIN_MPU_SDA     GPIO_NUM_7
#define PIN_MPU_SCL     GPIO_NUM_8

// joystick: VRx = GPIO20 (ADC1 ch4), VRy = GPIO21 (ADC1 ch5)
#define JOY_ADC_X       ADC_CHANNEL_4
#define JOY_ADC_Y       ADC_CHANNEL_5
#define PIN_JOY_SW      GPIO_NUM_26

// buttons (each one to GND): the names used on the screen
#define PIN_BTN_STOP    p4_a_pin()          // "A"
#define PIN_BTN_A       GPIO_NUM_25         // "B"
#define PIN_BTN_B       GPIO_NUM_46         // "C"
#define PIN_BTN_START   GPIO_NUM_47         // "MENU"
#define PIN_BTN_SELECT  GPIO_NUM_48         // "MODE"

// DHT11 (the board already has a 10k pull-up on this pin)
#define PIN_DHT         GPIO_NUM_36

// the ESP32-S3-CAM board: 2 wires + GND (+ 5V)
#define PIN_CAM_TX      GPIO_NUM_2          // -> GPIO21 of the camera board
#define PIN_CAM_RX      GPIO_NUM_3          // <- GPIO47 of the camera board
#define CAM_BAUD        3000000

#define SCREEN_W 320
#define SCREEN_H 240
#define SD_MOUNT  "/sd"
#define SONGS_DIR "/sd/songs"
