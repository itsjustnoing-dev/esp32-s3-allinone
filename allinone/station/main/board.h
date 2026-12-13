// Pin map - identical wiring to the DOOM board, plus the DHT11
#pragma once
#include "driver/gpio.h"
#include "sdkconfig.h"
#if CONFIG_IDF_TARGET_ESP32P4
#include "board_p4.h"   // the ESP32-P4-NANO board (allinone/common)
#else

// ILI9341 screen (SPI2)
#define PIN_LCD_SCK     GPIO_NUM_12
#define PIN_LCD_MOSI    GPIO_NUM_11
#define PIN_LCD_MISO    GPIO_NUM_13
#define PIN_LCD_CS      GPIO_NUM_10
#define PIN_LCD_DC      GPIO_NUM_9
#define PIN_LCD_RST     GPIO_NUM_14
#define LCD_SPI_HZ      (40 * 1000 * 1000)  // 80 MHz glitches on this panel
#define LCD_MADCTL      0x68                // landscape, same as the DOOM build

// XPT2046 touch shares the screen bus; we only keep its CS high so it stays quiet.
#define PIN_TOUCH_CS    GPIO_NUM_16

// microSD (own SPI3 bus)
#define PIN_SD_SCK      GPIO_NUM_8
#define PIN_SD_MOSI     GPIO_NUM_15
#define PIN_SD_MISO     GPIO_NUM_46
#define PIN_SD_CS       GPIO_NUM_18

// ES7148 I2S DAC
#define PIN_I2S_MCLK    GPIO_NUM_7
#define PIN_I2S_BCLK    GPIO_NUM_4
#define PIN_I2S_LRCK    GPIO_NUM_5
#define PIN_I2S_DOUT    GPIO_NUM_6

// HW-504 joystick: VRx = GPIO1 (ADC1 ch0), VRy = GPIO2 (ADC1 ch1)
#define JOY_ADC_X       ADC_CHANNEL_0
#define JOY_ADC_Y       ADC_CHANNEL_1
#define PIN_JOY_SW      GPIO_NUM_21     // joystick click = select
#define PIN_BTN_STOP    GPIO_NUM_3      // extra button = STOP (action / back)
#define PIN_BTN_A       GPIO_NUM_39     // A      = same as a joystick click
#define PIN_BTN_B       GPIO_NUM_40     // B      = same as the GPIO3 button
#define PIN_BTN_START   GPIO_NUM_41     // START  = settings / done
#define PIN_BTN_SELECT  GPIO_NUM_42     // SELECT = refresh / show-hide password

// DHT11 temperature + humidity sensor (data pin, 10k pull-up to 3V3)
#define PIN_DHT         GPIO_NUM_47

#define SCREEN_W 320
#define SCREEN_H 240

#define SD_MOUNT  "/sd"
#define SONGS_DIR "/sd/songs"
#endif
