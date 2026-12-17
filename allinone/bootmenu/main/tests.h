#pragma once
#include <stdint.h>
// Settings > Tests: screen, buttons, joystick, touch, sound, SD, camera, IR, motion, temperature
void tests_menu(uint16_t accent);
void joystick_setup(unsigned short accent);   // push up, push right (only the ESP32-P4 board)
