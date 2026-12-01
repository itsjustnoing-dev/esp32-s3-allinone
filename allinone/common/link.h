// Main ESP side of the link to the ESP32-S3-CAM board (see link_proto.h for the wires).
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "link_proto.h"

// Start the wires and look for the camera board (waits up to wait_ms for an answer).
// true = it answered. Uses SPI3 on GPIO 8/15/46/18 (where the old SD module was).
bool link_start(int wait_ms);
void link_stop(void);              // give the SPI3 pins back (e.g. to try an old SD module)
bool link_ping(lk_info_t *info);   // ask "are you there?" (+ its info). false = no answer
bool link_alive(void);             // did the last message get an answer?
bool link_set_hz(int hz);          // speed of the wires (default 26.7 MHz)
int link_get_hz(void);

// Make the camera board's SD card show up as "/sd" here, so fopen("/sd/...") etc. just work.
bool link_mount_sd(const char *mount_point);

// For the apps: start the link + mount "/sd" in one go (see link.c). false = not available.
bool link_sd(const char *mount_point, int wait_ms);

// Ask the camera board to take a photo. path_out gets e.g. "/sd/pictures/camera/IMG_0003.jpg"
bool link_photo(char *path_out, int path_size);

// Camera (see link_proto.h for the LKC_ settings, LKP_ photo sizes and LKR_ recording modes)
int link_cam_frame(uint8_t *jpg, int max, uint32_t *number, lk_frame_t *info); // newest live picture (JPEG)
bool link_cam_set(int what, int value);
bool link_photo_size(int size, char *path_out, int path_size);                 // LKP_HD ... (-1 = the set size)
bool link_rec_start(int mode, int interval_ms, char *path_out, int path_size);  // start a video
bool link_rec_stop(lk_rec_t *out);
bool link_rec_status(lk_rec_t *out);
bool link_ai_set(int mode);              // LKA_OFF / LKA_FACE / LKA_HAND
bool link_ai_result(lk_ai_t *out);

// Low level: one request + its answer. Returns the answer's status (0 ok, errno number, or -1 = no answer).
int link_call(uint8_t cmd, int32_t arg, const void *data, int len, void *out, int out_max,
              int *out_len, int32_t *out_arg, int timeout_ms);
