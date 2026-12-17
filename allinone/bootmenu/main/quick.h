// The panel that comes down from the top of the home screen, like on a phone: volume, brightness and 4 quick buttons.
// Open it: pull down from the top edge, tap the little speaker / sun, or press * on the keypad.
#pragma once
#include <stdbool.h>
#include <stdint.h>
enum { QP_NONE = 0, QP_WIFI, QP_LIGHT, QP_RECORD, QP_SETTINGS };
int quick_panel(uint16_t accent, bool *light_on);       // returns which button you pressed (the light of the camera board: *light_on)
bool quick_pull(void);                                  // call it in the loop: true = a finger pulls down from the top edge
void quick_levels(int x, int y, uint16_t col);          // the little speaker + sun with their numbers (82 x 16)
