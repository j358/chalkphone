/* 3x4 matrix keypad: 0-9, * and #, reported once per press. */
#pragma once

typedef void (*keypad_cb_t)(char key);     // called from the keypad task

#include <stdbool.h>

/* Wiring: 0 = GPIO 5-7 and 15-18 (phone 1), 1 = GPIO 0 and 35-40 (phone 3),
 * 2 = GPIO 3, 8, 15-18 and 46 (phone 2). See keypad.c. */
#define KEYPAD_LAYOUTS  3

void keypad_start(int layout, keypad_cb_t cb);
bool keypad_uses_gpio(int layout, int gpio);    // e.g. GPIO 0, the BOOT button
