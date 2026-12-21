# PhoneClient

ESP32‑S3 firmware for the ChalkPhone device (ESP‑IDF). Design: [Design/phone-client/](../../Specifications/Design/phone-client/), starting with [firmware-overview.md](../../Specifications/Design/phone-client/firmware-overview.md).

## Build and flash

```bash
cp main/secrets.example.h main/secrets.h     # once; fill in Wi-Fi and SIP account (gitignored)
idf.py set-target esp32s3                     # once
idf.py menuconfig                             # ChalkPhone → SIP server address (required; the build fails until set)
idf.py build flash monitor
```

- `sdkconfig` is generated and gitignored; settings that matter are in `sdkconfig.defaults` and `main/Kconfig.projbuild`.
- Always build optimised (`CONFIG_COMPILER_OPTIMIZATION_PERF`, already in the defaults); audio needs it.
- The SIP account comes from `Source/Backend/scripts/account.sh add 101 "ChalkPhone 1"` on the server.

## Hardware

ESP32‑S3 N16R8, `USB‑OTG` jumper soldered, handset plugged in directly (no hub), keypad on GPIO 5–7 and 15–18. See [board.md](../../Specifications/Architecture/hardware/board.md) and [handsets.md](../../Specifications/Architecture/hardware/handsets.md).

## Moved from KidPhone

Renamed on 2026‑10‑28 ([ADR-010](../../Specifications/Decisions/ADR-010-rename-to-chalkphone.md)): `kidphone_main.c` → `chalkphone_main.c`, `CONFIG_KIDPHONE_*` → `CONFIG_CHALKPHONE_*`. An `sdkconfig` from the old tree won't carry its ChalkPhone settings across; re‑run `menuconfig` if you changed defaults. The NVS namespace stays `kidphone` so phones keep their redial number.
