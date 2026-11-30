#pragma once
#include <stdbool.h>

// Bluetooth Low Energy remote control (Nordic-UART-style service).
// The phone/PC web page sends text commands ("toggle\n", "play 5\n", ...)
// and receives JSON lines back (status, song list).

void remote_start(void);                 // turn Bluetooth on and advertise as "ESP32 Media Player"
void remote_stop(void);                  // turn Bluetooth off
bool remote_is_on(void);
bool remote_connected(void);
bool remote_get_command(char *out, int out_len);   // next received command line, if any
void remote_send(const char *line);      // send one JSON line (a newline is added)
