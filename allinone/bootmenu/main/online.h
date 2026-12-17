// The home screen is online (ESP32-P4 board): the weather card, and the Phone Remote screen. See online.c.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "sdkconfig.h"

#if CONFIG_IDF_TARGET_ESP32P4
#define HAVE_ONLINE 1
typedef struct { bool ok; float temp; int code; bool day, fahrenheit; char town[40]; } home_wx_t;
void online_start(void);                  // WiFi + web page + weather in the background
bool home_weather(home_wx_t *w);          // false = none yet (no WiFi)
void remote_screen(uint16_t accent);      // Phone Remote: the address, the QR code and the 4-digit code
#else
#define HAVE_ONLINE 0
#endif
