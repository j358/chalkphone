# ADR-018: Firmware Is Installed and Updated from the Browser over USB

## Status
Accepted (2026-12-29; proposed 2026-12-28, revised after firmware review)

## Context
A phone is set up from the browser over USB ([ADR-013](ADR-013-phone-setup-from-browser.md)), but getting the firmware onto the board still needs ESP‑IDF or esptool on a developer's computer. That stops anyone else from building a phone, and there's no way to update a phone already in a home. The partition table already has two app slots for over‑the‑air updates, but nothing uses them yet.

The setup page already holds the right connection. Web Serial reaches the board's USB‑serial bridge on the power and setup port, and opening that port already drives the bridge's reset and boot‑mode lines ([device-setup §4](../Design/phone-client/device-setup.md#4-browser-side)), which is how esptool flashes these boards today. The chip's ROM bootloader can't be overwritten, so a failed write can always be retried.

## Decision
- **The web app installs and updates the firmware over USB**, on the phone setup page, through Web Serial in Chrome or Edge, the same as setup. It uses Espressif's `esptool-js`, pinned to one version and bundled into the app.
- **The firmware comes from the server**, never from a third party. CI builds it with each release, and it ships inside the web image under `firmware/<firmware version>/`, with a manifest that lists each file and where it goes. So each server offers exactly the firmware released with it.
- **One write set, and it never touches the settings.** Installing on a blank board and updating a ChalkPhone write the same regions: bootloader, partition table, the OTA slot marker and the app. They **never write `nvs`**, which holds the Wi‑Fi, the login and the phone's private key.
  - **Why the same set:** writing the bootloader every time keeps it matched to the app across ESP‑IDF upgrades.
  - **Why never `nvs`:** a phone whose app is crashing doesn't answer, looks blank, and must not lose its settings to a reinstall.
  - **Factory reset stays a separate, explicit step:** the setup page's Erase, which sends `CLEAR`.
- **The firmware version changes only when the firmware does.** It's the last commit that touched `Source/PhoneClient` (or a firmware tag). CI sets ESP‑IDF's project version to it, so the version the phone reports matches the manifest's, and a server release that doesn't change the firmware offers no update.
- **Checks before writing:** the chip is an ESP32‑S3 with 16 MB of flash. After writing, every region is verified.
- **The partition table keeps `nvs` at `0x9000` with its current size.** Moving it needs a new ADR, because it would strand every phone's settings.
- **Updates over Wi‑Fi are deferred.** The second app slot stays reserved for them.

## Alternatives

| Option | Why not |
|---|---|
| ESP‑IDF or esptool on a computer (today) | A toolchain or Python install for every builder; fine for developers only |
| The browser fetches firmware from GitHub releases | Cross‑origin fetches are blocked without CORS, a third party sits in the path, and the firmware may not match the server's version |
| One merged image written from address 0 | Simplest to write, but it fills the gaps with blanks and so erases `nvs`: settings and key lost on every write |
| Install erases `nvs` | A phone that's crashing looks blank and would lose its key for nothing. Other firmware's data sits in another namespace, and the firmware already erases an `nvs` it can't read (`chalkphone_main.c`), so erasing gains nothing |
| Update writes only the app | Breaks when an ESP‑IDF upgrade needs a newer bootloader. Writing the bootloader each time is safe, because the ROM bootloader still allows a retry |
| Compare against the server's release (`git describe` of the whole repo) | Every server release would offer every phone an update, even when the firmware hasn't changed |
| Updates over Wi‑Fi first | No cable needed, but it needs an update endpoint, a trigger, rollback and signing. It follows later, and USB stays the way to install and to recover a phone |

## Consequences
- **CI gains a firmware build** (ESP‑IDF container). It sets the project version to the firmware version and builds without the bench commands (`CHALKPHONE_BENCH_COMMANDS` is off by default). The web image carries the files and the manifest, a few MB.
- **The phone setup page gains Install and Update** (the same write, labelled for the case) and compares the phone's version with the manifest's ([device-setup §5](../Design/phone-client/device-setup.md#5-installing-firmware)).
- **No firmware change is needed.** The phone already reports its version, and the partition table already has the slots.
- **Development builds** report a `-dirty` or local version, so they always show as different from the server's. That's expected.
- **Boards whose bridge doesn't drive boot mode** need "hold BOOT while plugging in". The Help page says so.
- **Trust:** a phone runs whatever its server serves. That's the same trust a parent already places in the server for settings and certificates. The flash isn't encrypted either: anyone holding the phone and a USB cable can read its key or flash other firmware. That's true today and out of scope for a DIY device ([ADR-013](ADR-013-phone-setup-from-browser.md)). Disabling the account remains the remedy for a lost phone.
