// MPU6050 (or MPU6500 / MPU9250) motion sensor on I2C: tilt + shake.
#pragma once
#include <stdbool.h>

bool mpu_init(void);              // finds the sensor (then it sleeps)
void mpu_on(void);                // start reading it (a game that uses tilt / shake)
void mpu_off(void);               // stop + sleep (and the board LED off again: it shares the wire)
bool mpu_present(void);           // a sensor answered
bool mpu_calibrated(void);        // the 3-step setup was done (we know which way is right / down)
bool mpu_ready(void);             // present && calibrated

// Tilt, about -1..1 (it's the sine of the angle). x > 0: the RIGHT side is lower (a ball rolls right),
// y > 0: the side near you is lower (a ball rolls down the screen). 0, 0 = flat.
void mpu_tilt(float *x, float *y);
bool mpu_shaken(void);            // true once after each shake
// Quick pushes since the last call (in g, summed over the 100-per-second readings), along the same
// x / y as mpu_tilt: what a box would feel when you shake the device. Resets each call.
void mpu_motion(float *x, float *y);

// Setup: hold the device still in each position and call mpu_cal_capture(step).
// step 0 = flat, 1 = right side down, 2 = near side down. Returns false if it wasn't tilted enough.
bool mpu_cal_capture(int step);
bool mpu_cal_finish(void);        // works out the directions and saves them
void mpu_set_flat(void);          // "this is level now" (keeps the directions)
void mpu_flip(bool left_right, bool up_down);   // turn a direction around (and save)
