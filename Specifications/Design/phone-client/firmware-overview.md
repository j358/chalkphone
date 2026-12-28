# PhoneClient Firmware Overview

> **Related:** [Architecture/hardware/board.md](../../Architecture/hardware/board.md), [ADR-004 Custom SIP user agent](../../Decisions/ADR-004-custom-sip-user-agent.md)
>
> Index doc: no FRs of its own. The design items are in the sibling docs below.

ESP‑IDF project in [`Source/PhoneClient`](../../../Source/PhoneClient). Target ESP32‑S3 N16R8.

## 1. Modules

| Module | Files | Design item |
|---|---|---|
| Main / call controls | `chalkphone_main.c` | [DS-PHN-004 call-controls](call-controls.md) |
| Keypad (layouts, self‑test) | `keypad.c` | [DS-PHN-004](call-controls.md) |
| Status LED | `led.c` | [DS-PHN-004](call-controls.md) |
| USB audio host | `usb_audio.c` | [DS-PHN-001 usb-handset](usb-handset.md) |
| Handset buttons (HID) | `buttons.c` | [DS-PHN-001](usb-handset.md) |
| Audio engine, RTP, tones | `audio.c` | [DS-PHN-002 audio-pipeline](audio-pipeline.md) |
| Rate conversion | `rate_convert.c` | [DS-PHN-002](audio-pipeline.md) |
| AGC | `agc.c` | [DS-PHN-002](audio-pipeline.md) |
| Codecs | `g722.c`, `g711.c` | [DS-PHN-002](audio-pipeline.md) |
| Jitter buffer | `jitter.c` | [DS-PHN-002](audio-pipeline.md) |
| SIP user agent | `sip.c`, `sip_msg.c`, `digest.c` | [DS-PHN-003 sip-ua](sip-user-agent.md) |
| Wi‑Fi | `wifi.c` | [DS-PHN-003](sip-user-agent.md) |
| Setup over USB serial *(not built)* | — | [DS-PHN-005 device-setup](device-setup.md) |

Each long‑running part is its own FreeRTOS task (USB library, UAC, buttons, keypad, audio, SIP). They talk through queues and callbacks; UI callbacks in main take one mutex so button, key and call events never interleave.

## 2. Configuration

| Setting | Where | Notes |
|---|---|---|
| Wi‑Fi, server, SIP account, Wi‑Fi TX power, keypad wiring | NVS namespace `kidphone`, written over USB serial ([device-setup.md](device-setup.md)) | Read at boot. `Tools/phone_setup.py` or the setup page writes them. With none stored, the phone falls back to `secrets.h`, or with no `secrets.h` either, blinks white and waits for setup |
| Fallback before setup: Wi‑Fi, SIP accounts | `main/secrets.h` (gitignored, optional; copy `secrets.example.h`) | Compiled in. One image serves several phones: `SIP_ACCOUNTS` maps a board's Wi‑Fi MAC to its SIP account, Wi‑Fi TX power (2–20 dBm; outside that it is clamped, with a warning in the log) keypad wiring ([board §3](../../Architecture/hardware/board.md#3-keypad-wiring)) and, optionally, its own SIP server (a test server instead of `menuconfig`'s); an unlisted board uses `SIP_USER`/`SIP_PASSWORD`. The boot log prints `Settings from setup` or `Settings from secrets.h` |
| Server address, ports, registration lifetime, SIP trace, default Wi‑Fi TX power, LED GPIO | `menuconfig` → **ChalkPhone** (`CONFIG_CHALKPHONE_*`) | Defaults in `Kconfig.projbuild` |
| Redial target | NVS namespace `kidphone`, key `redial` | Name pinned ([ADR-010](../../Decisions/ADR-010-rename-to-chalkphone.md)) |

Settings in NVS mean one image serves every phone and a server move needs no reflash ([FR-PHN-018](../../Requirements/domain/phone-device.md#6-connectivity), [FR-PHN-020](../../Requirements/domain/phone-device.md#7-setup)). `menuconfig`'s server address is only a default for `secrets.h` builds; the image builds without one.

## 3. Build

- **Always the optimised build** (`CONFIG_COMPILER_OPTIMIZATION_PERF`) at 240 MHz, set in `sdkconfig.defaults`. The 48↔16 kHz round trip costs about 2.0 ms per 20 ms frame optimised, 8.9 ms at ESP‑IDF's default `-Og` at 160 MHz.
- **Partitions** (`partitions.csv`): two 4 MB OTA slots and 7.9 MB LittleFS.
- **Releases** (to come, [ADR-018](../../Decisions/ADR-018-firmware-from-the-browser.md)): CI builds the firmware with each release and the web image carries it. CI sets ESP‑IDF's project version to the firmware version, the last commit that touched `Source/PhoneClient`, which the phone reports in its `SETUP` reply ([device-setup §5](device-setup.md#5-installing-firmware)).
- **Wi‑Fi TX power** capped at 8 dBm by default (`CONFIG_CHALKPHONE_WIFI_TX_DBM`) to reduce mic growl ([handsets §4.1](../../Architecture/hardware/handsets.md#41-wifi-growl-ab13x)).

## 4. Debugging

- Serial log; `CONFIG_CHALKPHONE_SIP_TRACE` logs every SIP message.
- A 10 s stats line in calls: RTP late/resync counts, mic misses, AGC raw speech and background estimates.
- [`Tools/serial_capture.py`](../../../Tools/serial_capture.py) captures a session to a file.
