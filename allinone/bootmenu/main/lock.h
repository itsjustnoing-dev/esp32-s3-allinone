// Password lock (Settings > Password lock): a code at power-on, a secret button pattern if you forget it.
#pragma once
#include <stdbool.h>
#include <stdint.h>
bool lock_enabled(void);
void lock_at_start(uint16_t accent);   // shows the lock screen after a power-on (not after app switches)
void lock_settings(uint16_t accent);   // make / change / remove the password
