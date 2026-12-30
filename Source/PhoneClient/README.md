# PhoneClient

ESP32‑S3 firmware for the ChalkPhone device (ESP‑IDF). Design: [Design/phone-client/](../../Specifications/Design/phone-client/), starting with [firmware-overview.md](../../Specifications/Design/phone-client/firmware-overview.md).

## Build and flash

```bash
cp main/secrets.example.h main/secrets.h     # once; fill in Wi-Fi and SIP account (gitignored)
idf.py set-target esp32s3                     # once
idf.py menuconfig                             # ChalkPhone → SIP server address (optional: a phone set up over USB has its own)
idf.py build flash monitor
```

- `sdkconfig` is generated and gitignored; settings that matter are in `sdkconfig.defaults` and `main/Kconfig.projbuild`.
- Always build optimised (`CONFIG_COMPILER_OPTIMIZATION_PERF`, already in the defaults); audio needs it.
- The SIP account comes from `Source/Backend/scripts/account.sh add 101 "ChalkPhone 1"` on the server.
- **Releases:** CI builds this firmware into the web image, and the phone setup page installs or updates it over USB ([device-setup §5](../../Specifications/Design/phone-client/device-setup.md#5-installing-firmware)). The version is the last commit that touched this directory, written to `version.txt`; `release.py build <dir>` packs a build with its `manifest.json`.

## Hardware

ESP32‑S3 N16R8, `USB‑OTG` jumper soldered, handset plugged in directly (no hub), keypad on GPIO 5–7 and 15–18. See [board.md](../../Specifications/Architecture/hardware/board.md) and [handsets.md](../../Specifications/Architecture/hardware/handsets.md).

## Moved from KidPhone

Renamed on 2026‑10‑28 ([ADR-010](../../Specifications/Decisions/ADR-010-rename-to-chalkphone.md)): `kidphone_main.c` → `chalkphone_main.c`, `CONFIG_KIDPHONE_*` → `CONFIG_CHALKPHONE_*`. An `sdkconfig` from the old tree won't carry its ChalkPhone settings across; re‑run `menuconfig` if you changed defaults. The NVS namespace stays `kidphone` so phones keep their redial number.
