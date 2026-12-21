/*
 * Handset buttons, read straight from the HID interrupt IN endpoint.
 *
 * usb_host_hid 1.2.1 never delivered a report from this handset, so this is its own USB host
 * client: it opens the handset alongside the UAC driver, claims only the HID interface, and
 * keeps one interrupt transfer in flight. It reads the HID report descriptor first: the handset
 * sends no reports at all until the host has done that (Windows always does).
 *
 * Never send GET_REPORT: the handset STALLs it and polling it hung the USB host stack (see README).
 *
 * Button positions come from the report descriptor: Consumer Play/Pause (or Telephony Hook
 * Switch / Flash) is the phone button, Consumer Volume Up / Down are + and -. The two handsets
 * seen so far:
 *   AB13X (0b21): one byte, no report ID: 0x10 phone, 0x40 +, 0x80 -
 *   0b23:         01 xx yy (report ID 1): xx bit 0 phone, bit 1 +, bit 2 -; yy bit 0 Flash
 *   12d1:3a07:    two bytes, no report ID: bit 2 Play/Pause (phone), bit 8 +, bit 9 -, bit 10 Flash
 *                 (phone); bits 0-1 and 3-7 are next/previous track, mute, stop and app controls
 * If the descriptor can't be read or has none of these, the AB13X layout is assumed. A read that
 * fails (a bus error) is retried after clearing the endpoint.
 *
 * Callbacks fire on press edges, plus BTN_PHONE_LONG once the phone button has been held for
 * BUTTONS_LONG_MS (still held).
 *
 * With boot_button, the board's BOOT button (GPIO0) acts as a second phone button, for testing
 * without a handset. Boards whose keypad uses GPIO0 pass false.
 */
#pragma once

#include <stdbool.h>

#define BUTTONS_LONG_MS 1000

typedef enum { BTN_PHONE, BTN_VOL_UP, BTN_VOL_DOWN, BTN_PHONE_LONG } button_t;

typedef void (*button_cb_t)(button_t button);  // called from the buttons task

/* The USB host library must already be installed (usb_audio_start). */
void buttons_start(button_cb_t cb, bool boot_button);
