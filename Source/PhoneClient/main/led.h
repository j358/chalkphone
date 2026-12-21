/* On-board WS2812 status LED. Safe to call from any task. */
#pragma once

#include <stdint.h>

typedef struct { uint8_t r, g, b; } led_color_t;

#define LED_OFF         ((led_color_t){ 0, 0, 0 })
#define LED_NO_WIFI     ((led_color_t){ 16, 0, 0 })     // dim red
#define LED_REGISTERING ((led_color_t){ 32, 16, 0 })    // amber
#define LED_REGISTERED  ((led_color_t){ 0, 24, 0 })     // green
#define LED_IN_CALL     ((led_color_t){ 0, 0, 40 })     // blue (flashing while ringing)
#define LED_CALLING     ((led_color_t){ 0, 24, 24 })    // cyan (flashing while calling out)
#define LED_SIP_FAILED  ((led_color_t){ 32, 0, 32 })    // magenta: server reachable but registration refused
#define LED_NEEDS_SETUP ((led_color_t){ 12, 12, 12 })   // white, blinking slowly: no settings, waiting for setup

void led_init(int gpio);
void led_set(led_color_t c);
