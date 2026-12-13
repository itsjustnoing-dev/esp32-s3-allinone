// The ESP32-P4-NANO's own parts: power for GPIO46..48, SD card slot, sound chip. Only used in P4 builds.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "driver/i2c_master.h"

void p4_board_init(void);                 // safe to call more than once
i2c_master_bus_handle_t p4_i2c(void);     // the shared I2C bus (GPIO7 / GPIO8)
bool p4_sd_mount(const char *mount);      // the SD slot on the board, 4 wires at 40 MHz
bool p4_sd_ok(void);
void p4_sd_info(uint32_t *total_mb, uint32_t *free_mb);
bool p4_codec_start(void);                // the ES8311 + amplifier (call after I2S runs: it needs its clock)
bool p4_codec_found(void);
