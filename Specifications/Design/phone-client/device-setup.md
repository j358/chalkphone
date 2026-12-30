# Device Setup over USB Serial (DS-PHN-005)

> **Realises:** [FR-PHN-018 to FR-PHN-022](../../Requirements/domain/phone-device.md#7-setup), [FR-PHN-024 to FR-PHN-027](../../Requirements/domain/phone-device.md#7-setup), [FR-SEC-018, FR-SEC-019](../../Requirements/domain/security-and-privacy.md#4-provisioning-secrets), [FR-PHN-029](../../Requirements/domain/phone-device.md#7-setup)
>
> **Decision basis:** [ADR-013 Phone setup from the browser](../../Decisions/ADR-013-phone-setup-from-browser.md), [ADR-018 Firmware from the browser](../../Decisions/ADR-018-firmware-from-the-browser.md)
>
> **Status:** partial. Protocol v1 is built on the phone (`setup.c`, `identity.c`, with `Tools/phone_setup.py` as the terminal route) and in the web app (the phone setup page, `/phones/<number>/setup`). The certificate round trip works on the bench against an internet‑mode test server; not yet tried from the setup page with a real phone.

How a phone running the shared firmware image gets its Wi‑Fi, server, account and certificate, from the parent web app or any serial terminal.

## 1. Flow

```text
 Browser (setup page)                     Server                        Phone (USB serial)
  parent types Wi-Fi SSID + password
  (kept in the page only)  ── ask for phone settings ──►  number, SIP password,
                           ◄─────────────────────────────  server host/port
  open serial port (Web Serial) ───────────────────────────────────────►  "chalkphone setup v1"
  send settings block (incl. Wi-Fi) ───────────────────────────────────►  validate, store in NVS
                                                                          (certificate) make key pair
                           ◄──────────────────────────────────────────── CSR
  CSR ───────────────────────────────►  phone CA signs
  certificate ◄──────────────────────
  send certificate ────────────────────────────────────────────────────►  store, reboot, connect
```

The Wi‑Fi password goes only from the page to the phone ([FR-SEC-018](../../Requirements/domain/security-and-privacy.md#4-provisioning-secrets)). The private key never leaves the phone ([FR-SEC-019](../../Requirements/domain/security-and-privacy.md#4-provisioning-secrets)).

## 2. Serial protocol (v1)

Line‑based ASCII on the console UART (the board's USB‑serial bridge) at 115200 baud, 8N1, so a terminal works too ([FR-PHN-021](../../Requirements/domain/phone-device.md#7-setup)). Lines end in CR, LF or both, up to 2048 bytes (a base64 certificate is about 700). Commands are case‑insensitive; keys aren't. The phone doesn't echo, so a terminal needs local echo on. Replies end in CRLF.

| Host sends | Phone answers | Meaning |
|---|---|---|
| `SETUP` | `OK chalkphone setup v1 <firmware version>` | Open a session, staging a copy of the stored settings. The log pauses until the session ends |
| `SET <key> <value>` | `OK` or `ERR <reason>` | Stage one setting. The value is percent‑encoded; leaving it out clears an optional key |
| `SHOW` | `<key> <value>` per key, then `OK` | The staged settings, percent‑encoded. Passwords show as `*` when set, never their value. Last come `key p256` or `key p384` (the stored key's curve; a bare `key` when there's none), then `cert <YYYY-MM-DD>` and `ca <YYYY-MM-DD>`, the day each stops being valid, or the bare word when there's none. The `key` line's presence tells a host the firmware takes `CSR p384` |
| `SCAN` | `AP <rssi> <open\|wep\|psk\|enterprise> <ssid>` per network, then `OK <listed> <hidden>`, or `ERR scan: <reason>` | The Wi‑Fi networks the phone can see, for the page's picker. The SSID is percent‑encoded. Strongest first, one line per SSID (its strongest), at most 20. Hidden networks are only counted. OWE counts as `open`, every enterprise variant as `enterprise`. Refused during a call (`ERR scan: in a call`); a connected phone stays connected. About 3 s, so a host allows 8 s. Firmware without it answers `ERR unknown command SCAN`, and the page falls back to a typed SSID |
| `CSR [p256\|p384]` | `CSR <base64 DER>` | For mutual TLS: a PKCS#10 request for the phone's key, `CN=chalkphone-<sip_user>, O=ChalkPhone`, signed with the curve's hash (SHA‑256 for P‑256, SHA‑384 for P‑384). Without an argument, P‑256, so older pages keep working; the setup page asks for `p384`, the default ([tls-and-srtp §3](../backend/tls-and-srtp.md#3-pki)). The first `CSR` makes the key and stores it at once; later ones reuse it, unless they ask for the other curve, which replaces it (the old certificate then no longer matches). Under a second (P‑384: 0.4 s) |
| `SET cert <base64 DER>` | `OK` or `ERR <reason>` | For mutual TLS: stage the signed certificate. Checked now, not at `COMMIT`: it must parse and match the phone's key (`ERR cert: does not match this phone's key`, `ERR cert: this phone has no key yet (send CSR first)`) |
| `SET ca <base64 DER>` | `OK` or `ERR <reason>` | The ChalkPhone root, to check the server against. Must be a CA certificate |
| `COMMIT` | `OK` then restart, or `ERR missing <key>` | Check that the required keys are set, write NVS (with the staged certificate and root), restart |
| `ABORT` | `OK` | Drop the staged settings, end the session |
| `CLEAR` | `OK` then restart | Erase the settings, the key, the certificate and the root (factory reset); keep the redial number |

Anything but `SETUP` outside a session answers `ERR send SETUP first`. A session ends by itself after 2 minutes without a command, so a closed browser tab can't leave the log paused.

Because a session starts from the stored settings, a host sends only the keys that change: moving a phone to a new server is `SETUP`, `SET sip_host …`, `COMMIT`.

**Keys.** Unknown keys are refused, so a typo can't half‑configure a phone.

| Key | Required | Value |
|---|---|---|
| `wifi_ssid` | yes | Up to 32 bytes |
| `wifi_pass` | no (open network) | Up to 64 bytes. Never shown |
| `sip_host` | yes | IP address or hostname, up to 63 bytes; no spaces or `<>"@:;,/\` |
| `sip_port` | no (5061 with TLS, else `menuconfig`, 5060) | 1–65535 |
| `sip_tls` | no (0) | 1: SIP over TLS. With a root (`ca`) the server must chain to it and its certificate must name `sip_host` (a DNS name, or an IP for an IP SAN), so a server can move by a DNS change |
| `sip_user` | yes | The phone's number, up to 31 bytes; same characters as `sip_host` |
| `sip_pass` | yes | Up to 63 bytes. Never shown |
| `wifi_tx_dbm` | no (`menuconfig`, 8) | 2–20: lower is less mic growl, higher reaches further ([handsets §4.1](../../Architecture/hardware/handsets.md#41-wifi-growl-ab13x)) |
| `keypad` | no (0) | The board's keypad wiring layout, 0–2 ([board §3](../../Architecture/hardware/board.md#3-keypad-wiring)) |
| `cert` | mutual TLS | Base64 DER, the phone's certificate alone (the server holds the phone CA that signed it). `SET` without a value clears it |
| `ca` | mutual TLS | Base64 DER, the ChalkPhone root. `SET` without a value clears it |

Text values may not hold control characters. `wifi_tx_dbm` and `keypad` belong to the board, not the account; the setup page keeps whatever the phone already has unless the parent changes it.

## 3. Storage

- NVS namespace `kidphone` (pinned by [ADR-010](../../Decisions/ADR-010-rename-to-chalkphone.md)), one key per setting, named as in the protocol. The key, certificate and root are DER blobs `dev_key`, `dev_cert` and `dev_ca`. Plain NVS: no flash encryption or secure boot, because the phone is a DIY device ([Security and Privacy](../../Requirements/domain/security-and-privacy.md)). Hygiene still applies: credentials are per phone, the key is made on the phone, nothing secret is in the firmware image, and passwords are never written to the log or shown by `SHOW`.
- At boot the firmware reads the stored settings. If the required ones are all there, they win entirely.
- **Otherwise, the change‑over fallback:** a build with the gitignored `secrets.h` uses its compiled‑in settings ([firmware-overview §2](firmware-overview.md#2-configuration)). Such a build holds every listed phone's password, so it stays on the machine that built it and is never shared or published. `secrets.h` is optional: the image builds without it, and that is the image to publish.
- **With neither,** the phone skips Wi‑Fi and SIP, the phone button does nothing, and the light blinks white once a second until it's set up ([FR-PHN-022](../../Requirements/domain/phone-device.md#7-setup)).

## 4. Browser side

- Web Serial in Chrome and Edge on desktop. The setup page explains the serial‑terminal route for other browsers.
- Web Serial needs a secure context: HTTPS, or `http://localhost` during development. Plain HTTP from a LAN address doesn't work ([web-app.md](../frontend/web-app.md)).
- The page is part of the parent web app ([web-app.md](../frontend/web-app.md)) and needs a signed‑in parent who owns the phone.
- **Opening the port restarts the phone** (seen in Chrome on Windows with the CH343 board): Chrome raises DTR/RTS on open, and the board's USB‑serial bridge wires them to reset and boot mode. An idle phone is back in about a second; a call in progress drops, so the page warns before connecting. Right after opening, the page sets both signals low (`setSignals`), then sends `SETUP` once a second until it gets an answer, for up to 15 s, which covers a phone that restarts anyway.
- The page sends `SETUP`, reads `SHOW` to see what's set, sends the changed keys with `SET`, then `COMMIT`. On any `ERR` it sends `ABORT` and shows the reason.
- **Picking the network:** after `SHOW`, the page sends `SCAN` (allowing 8 s) and lists the networks the phone sees, strongest first, with signal bars and how each is secured. Picking one fills the Wi‑Fi name and ticks or clears "Open network"; a password network still needs its password typed. Enterprise networks are listed but can't be picked (the phone can't join them); picking a WEP network shows a warning that it is easy to break. A note says the phone uses 2.4 GHz only, and how many hidden networks it saw, whose names must be typed. "Look again" sends `SETUP` and `SCAN` again; saving and erasing wait while a scan runs. Typing a name always works, and is all there is when the firmware has no `SCAN` (`ERR unknown command`) or the scan fails.
- **What it sends** (`lib/phoneSetup.ts`): the Wi‑Fi name if changed; the Wi‑Fi password if typed (required when the name changes, unless "Open network", which clears it); `wifi_tx_dbm` and `keypad` only if the parent changed them, except that a phone never set up (no Wi‑Fi name) starts with keypad layout 2, the current boards' wiring, and is sent it. A set‑up phone with no keypad setting shows 0, since the phone stores layout 0 as no setting; `sip_host` and `sip_port` if they differ from the server's (`GET /api/sip-server`: `SIP_HOST`, else `PUBLIC_URL`'s host, and `SIP_PORT`, default 5060).
- **The login:** a phone that already reports this number as `sip_user` with a password set keeps it, so changing Wi‑Fi doesn't swap passwords. Otherwise, or when the parent asks, the page issues fresh credentials (`POST /api/accounts/{number}/credentials`) just before sending them; if the save then fails, the next try issues new ones again, since the old password stopped working.
- **Before saving,** the page sends `SETUP` again, because the session may have ended by itself while the parent typed. Leaving the page sends `ABORT` and closes the port, so the phone's log resumes at once.
- **Erase** sends `CLEAR` after a confirm. Without Web Serial or a secure context, the page says what's needed and describes the terminal route.

## 5. Installing firmware

*Built. Updating is tested: both phones were updated from the setup page and kept their settings. Not yet tested: installing on a blank board, and retrying after a failed write ([ADR-018](../../Decisions/ADR-018-firmware-from-the-browser.md)): `src/lib/firmware.ts` and the setup page, `PhoneClient/release.py`, and the `firmware` stage of the web image's Dockerfile.*

- **Where the files come from:** the web image's `firmware/<firmware version>/`, built by CI with each release. Its `/firmware/manifest.json` gives the firmware version and the files with their flash offsets, sizes and SHA‑256. The page fetches them from its own server only, and checks each file's size and SHA‑256 before writing anything.
  - **The build:** a `firmware` stage in the web image's Dockerfile, on `espressif/idf:v5.5.5`, never with `secrets.h` or a local `sdkconfig`. `release.py` packs the build and refuses any region but the four below, and any build with a development setting on (bench commands, the insecure TLS check, the heap log, the TLS spike, or a compiled‑in server). The components are pinned to exact versions in `main/idf_component.yml`, and `dependencies.lock` is committed, so a release uses the components the phones were tested with.
  - **No firmware:** the web app answers a missing file with its `index.html`, so a manifest that isn't JSON means the server offers none, and the page hides Install and Update.
- **The firmware version** is the last commit that touched `Source/PhoneClient`, leaving out its `release.py` and README, which don't change what a phone runs (or a firmware tag). CI passes it as `FIRMWARE_VERSION` and the build writes it to `version.txt`, ESP‑IDF's project version, so the phone's `SETUP` reply and the manifest agree, and a release that doesn't change the firmware offers no update. Development builds report a local or `-dirty` version and always show as different.
- **The tool:** Espressif's `esptool-js`, pinned to one version and bundled into the app. It resets the board into the ROM bootloader over the bridge's DTR/RTS lines, the same lines that already restart the phone when the port opens ([§4](#4-browser-side)). Writes run at 921600 baud, and a failed write is tried once more at 460800 (a long or cheap cable). It's loaded only when a write starts, so the rest of the app doesn't carry it.
- **What is written.** Install and Update are the same write; only the label differs. Offsets are from `partitions.csv`:

  | Region | Offset | Written? |
  |---|---|---|
  | Bootloader | `0x0` | ✓, kept matched to the app across ESP‑IDF upgrades |
  | Partition table | `0x8000` | ✓. It must keep `nvs` at `0x9000` with its size; moving it needs a new ADR |
  | `nvs`: settings and key | `0x9000` | **never** |
  | `otadata`: which app slot boots | `0xF000` | ✓, reset to initial, so the board boots `ota_0` even if a later Wi‑Fi update had switched slots |
  | `phy_init` | `0x11000` | never |
  | `ota_0`: the app | `0x20000` | ✓ |
  | `ota_1`, `storage` | `0x420000`, `0x820000` | never |

- **Choosing the label:** the page opens the port and sends `SETUP`.
  - A reply `OK chalkphone setup v1 <version>` means a ChalkPhone. The page shows that version against the manifest's and offers **Update** when they differ.
  - No reply means a blank board, other firmware, or a ChalkPhone whose app isn't starting. The page offers **Install**. Because nothing touches `nvs`, a stuck ChalkPhone keeps its settings and key.
- **Factory reset** is separate and explicit: the page's **Erase** (`CLEAR`, [§4](#4-browser-side)), never a side effect of writing firmware.
- **Checks:**
  - **Before writing:** the bootloader must report an ESP32‑S3 with 16 MB of flash, or nothing is written.
  - **After writing:** each region is verified against its SHA‑256.
  - **Afterwards:** the board restarts, and the page sends `SETUP` again to read the new version.
- **Failure:** the page says what failed and offers **Try again**. The ROM bootloader is never overwritten, so a retry always works, even after an interrupted bootloader write. If the bridge can't reach boot mode, the page says to hold **BOOT** while plugging in.
- **Without the cable:** a phone reports its version when it registers ([sip-user-agent §2](sip-user-agent.md#2-registration)), and its page in the web app shows it, with a note to set it up over USB when the server offers a different version (FR-PHN-029).
- **After an install:** a board with no ChalkPhone settings blinks white, and the page goes on to setup ([§1](#1-flow)). A board that had settings keeps them and connects as before.

## 6. Tests

- **Bench, 2026‑11‑19, phone 3 (`0B23` handset):** each `ERR` path (command before `SETUP`, unknown key, out‑of‑range number, disallowed character, bad percent‑encoding, `cert`, `CSR`, `COMMIT` with a required key missing). The log was silent while the session was open and resumed after `ABORT`. A blank phone on an image built without `secrets.h` waited for setup, was set up with `Tools/phone_setup.py`, restarted and registered. `CLEAR` returned a `secrets.h` build to its fallback.
- **Web Serial, 2026‑11‑19:** `Tools/web_serial_setup.html`, a bench page served from `http://localhost`, connected in Chrome, rode out the restart on open, and disconnected and reconnected cleanly. It is the reference for the web app's setup page.
- **Web app, unit (`serial.test.ts`, `phoneSetup.test.ts`):** riding out a restart (boot lines skipped, `SETUP` resent); a timed‑out wait leaves no stale waiter; `SHOW` parsing and percent‑coding; `ERR` reasons; passwords masked in the trace; which keys are sent and when a new login is issued.
- **Web app, `SCAN` (2026‑12‑24, unit tests and Playwright with a simulated phone):** networks parsed in order with names decoded and stray lines skipped; firmware without `SCAN` falls back to typing; a refusal shows the phone's reason; picking sets the name and "Open network", keeps a password typed for the same network and drops one typed for another; enterprise networks can't be picked. **Not yet tried against a real phone.**
- **Web app, browser (2026‑11‑19, Playwright with a simulated Web Serial phone):** a blank phone set up with Wi‑Fi and a fresh login; the Wi‑Fi password appeared in no request to the server; a second visit kept the login and sent only the changed board settings; a refused value showed the phone's reason and sent `ABORT`. **Not yet tried against a real phone** (the serial port is reachable only from Chrome on Windows).
- **Mutual TLS, 2026‑12‑22, phone 3, internet‑mode test server:** `Tools/phone_setup.py --cert-api` ran `CSR`, the server signed it, `SET cert`, `SET ca`, `COMMIT`. After the restart the phone got the time by SNTP, checked the server against the root and its IP SAN, presented its certificate, and registered (401, then 200).
- **`Tools/phone_setup.py`** drives the protocol: `--show`, `--clear`, or any of `--ssid`, `--wifi-pass`, `--host`, `--port`, `--user`, `--sip-pass`, `--tls`, `--tx-dbm`, `--keypad`; `--cert-api URL --login EMAIL` adds the certificate steps, with `--curve` (`p384` by default). Passwords given without a value are prompted for.
- **To do:** host‑side unit tests for the line parser and percent‑decoding.
