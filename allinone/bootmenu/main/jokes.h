// Jokes, riddles and fun facts (an app inside the Boot Manager)
#pragma once
#include <stdint.h>
void jokes_app(uint16_t accent);
const char *joke_random_line(void);   // one joke on one line (question + answer)
