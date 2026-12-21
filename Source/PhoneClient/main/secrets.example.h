/*
 * Optional, for stage 1 and test handsets: copy to secrets.h (gitignored) and fill in. A phone uses these
 * only until it is set up over USB serial (setup.h, Tools/phone_setup.py); without secrets.h the image
 * builds anyway, and a phone with no stored settings waits for setup.
 * The SIP account is created on the server with: scripts/account.sh add 101 "ChalkPhone 1"
 */
#pragma once

#define WIFI_SSID       "your-2.4GHz-network"   // the ESP32-S3 has no 5 GHz radio
#define WIFI_PASSWORD   "your-wifi-password"

// The default SIP account: used by any board not listed in SIP_ACCOUNTS.
#define SIP_USER        "101"
#define SIP_PASSWORD    "password-printed-by-account.sh"

// Optional: more phones from the same image, picked by the board's Wi-Fi MAC
// (printed by `esptool.py read_mac`, and logged at boot as "MAC ...: SIP account ...").
// Then the Wi-Fi transmit power in dBm, 2-20 (0 = the Kconfig default, 8): raise it for a phone far
// from the access point if its audio is choppy. Then the keypad wiring (a layout from keypad.h). Last,
// optionally, a SIP server for this phone only (e.g. a test server); leave it out to use menuconfig's.
// #define SIP_ACCOUNTS { \
//     { { 0x00, 0x11, 0x22, 0x33, 0x44, 0x55 }, "102", "password-printed-by-account.sh", 0, 0 }, \
// }
