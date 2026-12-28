# ADR-018: Firmware Is Installed and Updated from the Browser over USB

## Status
Proposed (2026-12-28)

## Context
A phone is set up from the browser over USB ([ADR-013](ADR-013-phone-setup-from-browser.md)), but getting the firmware onto the board still needs ESP‑IDF or esptool on a developer's computer. That stops anyone else from building a phone, and there's no way to update a phone already in a home. The partition table already has two app slots for over‑the‑air updates, but nothing uses them yet.

The setup page already holds the right connection. Web Serial reaches the board's USB‑serial bridge on the power and setup port, and opening that port already drives the bridge's reset and boot‑mode lines ([device-setup §4](../Design/phone-client/device-setup.md#4-browser-side)). The chip's ROM bootloader can't be overwritten, so a failed write can always be retried.

## Decision
- **The web app installs and updates the firmware over USB**, on the phone setup page, through Web Serial in Chrome or Edge, the same as setup. It uses Espressif's `esptool-js`, pinned to one version and bundled into the app.
- **The firmware comes from the server**, never from a third party. CI builds it with each release, and it ships inside the web image under `firmware/<version>/`, with a manifest that lists each file and where it goes. So each server offers exactly the firmware released with it.
- **Two modes:**
  - **Install**, for a blank board or one running other firmware: bootloader, partition table, the OTA slot marker and the app.
  - **Update**, for a ChalkPhone: the app and the OTA slot marker only. **An update never writes the settings area (`nvs`)**, which holds the Wi‑Fi, the login and the phone's private key. So an updated phone needs no new setup and no new certificate.
- **Checks before writing:** the chip is an ESP32‑S3 with 16 MB of flash. After writing, every region is verified.
- **Updates over Wi‑Fi are deferred.** The second app slot stays reserved for them.

## Alternatives

| Option | Why not |
|---|---|
| ESP‑IDF or esptool on a computer (today) | A toolchain or Python install for every builder; fine for developers only |
| The browser fetches firmware from GitHub releases | Cross‑origin fetches are blocked without CORS, a third party sits in the path, and the firmware may not match the server's version |
| One merged image written from address 0 | Simplest to write, but it fills the gaps with blanks and so erases `nvs`: settings and key lost on every update |
| Updates over Wi‑Fi first | No cable needed, but it needs an update endpoint, a trigger, rollback and signing. It follows later, and USB stays the way to install and to recover a phone |

## Consequences
- **CI gains a firmware build** (ESP‑IDF container) whose version, from `git describe`, is what the phone reports in its `SETUP` reply. The web image carries the files and the manifest, a few MB.
- **The phone setup page gains Install and Update**, and compares the phone's version with the server's ([device-setup §5](../Design/phone-client/device-setup.md#5-installing-firmware)).
- **No firmware change is needed.** The phone already reports its version, and the partition table already has the slots.
- **Boards whose bridge doesn't drive boot mode** need "hold BOOT while plugging in". The Help page says so.
- **Trust:** a phone runs whatever its server serves. That's the same trust a parent already places in the server for settings and certificates.
