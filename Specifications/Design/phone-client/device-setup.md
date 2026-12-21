# Device Setup over USB Serial (DS-PHN-005)

> **Realises:** [FR-PHN-018 to FR-PHN-022](../../Requirements/domain/phone-device.md#7-setup), [FR-SEC-018, FR-SEC-019](../../Requirements/domain/security-and-privacy.md#4-provisioning-secrets)
>
> **Decision basis:** [ADR-013 Phone setup from the browser](../../Decisions/ADR-013-phone-setup-from-browser.md)
>
> **Status:** partial. Protocol v1 without the certificate is built on the phone (`setup.c`, with `Tools/phone_setup.py` as the terminal route) and in the web app (the phone setup page, `/phones/<number>/setup`). Still to come: the certificate round trip.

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
  CSR ───────────────────────────────►  issuing CA signs
  certificate ◄──────────────────────
  send certificate ────────────────────────────────────────────────────►  store, reboot, connect
```

The Wi‑Fi password goes only from the page to the phone ([FR-SEC-018](../../Requirements/domain/security-and-privacy.md#4-provisioning-secrets)). The private key never leaves the phone ([FR-SEC-019](../../Requirements/domain/security-and-privacy.md#4-provisioning-secrets)).

## 2. Serial protocol (v1)

Line‑based ASCII on the console UART (the board's USB‑serial bridge) at 115200 baud, 8N1, so a terminal works too ([FR-PHN-021](../../Requirements/domain/phone-device.md#7-setup)). Lines end in CR, LF or both, up to 512 bytes. Commands are case‑insensitive; keys aren't. The phone doesn't echo, so a terminal needs local echo on. Replies end in CRLF.

| Host sends | Phone answers | Meaning |
|---|---|---|
| `SETUP` | `OK chalkphone setup v1 <firmware version>` | Open a session, staging a copy of the stored settings. The log pauses until the session ends |
| `SET <key> <value>` | `OK` or `ERR <reason>` | Stage one setting. The value is percent‑encoded; leaving it out clears an optional key |
| `SHOW` | `<key> <value>` per key, then `OK` | The staged settings, percent‑encoded. Passwords show as `*` when set, never their value |
| `CSR` | `CSR <base64 DER>` | For mutual TLS: make a P‑256 key pair in NVS, return a certificate request. Answers `ERR` until then |
| `SET cert <base64 DER>` | `OK` or `ERR` | For mutual TLS: store the signed certificate. Answers `ERR` until then |
| `COMMIT` | `OK` then restart, or `ERR missing <key>` | Check that the required keys are set, write NVS, restart |
| `ABORT` | `OK` | Drop the staged settings, end the session |
| `CLEAR` | `OK` then restart | Erase the settings (factory reset), keep the redial number |

Anything but `SETUP` outside a session answers `ERR send SETUP first`. A session ends by itself after 2 minutes without a command, so a closed browser tab can't leave the log paused.

Because a session starts from the stored settings, a host sends only the keys that change: moving a phone to a new server is `SETUP`, `SET sip_host …`, `COMMIT`.

**Keys.** Unknown keys are refused, so a typo can't half‑configure a phone.

| Key | Required | Value |
|---|---|---|
| `wifi_ssid` | yes | Up to 32 bytes |
| `wifi_pass` | no (open network) | Up to 64 bytes. Never shown |
| `sip_host` | yes | IP address or hostname, up to 63 bytes; no spaces or `<>"@:;,/\` |
| `sip_port` | no (`menuconfig`, 5060) | 1–65535 |
| `sip_user` | yes | The phone's number, up to 31 bytes; same characters as `sip_host` |
| `sip_pass` | yes | Up to 63 bytes. Never shown |
| `wifi_tx_dbm` | no (`menuconfig`, 8) | 2–20: lower is less mic growl, higher reaches further ([handsets §4.1](../../Architecture/hardware/handsets.md#41-wifi-growl-ab13x)) |
| `keypad` | no (0) | The board's keypad wiring layout, 0–2 ([board §3](../../Architecture/hardware/board.md#3-keypad-wiring)) |
| `cert` | mutual TLS | Base64 DER |

Text values may not hold control characters. `wifi_tx_dbm` and `keypad` belong to the board, not the account; the setup page keeps whatever the phone already has unless the parent changes it.

## 3. Storage

- NVS namespace `kidphone` (pinned by [ADR-010](../../Decisions/ADR-010-rename-to-chalkphone.md)), one key per setting, named as in the protocol. Plain NVS: no flash encryption or secure boot, because the phone is a DIY device ([Security and Privacy](../../Requirements/domain/security-and-privacy.md)). Hygiene still applies: credentials are per phone, the key is made on the phone, nothing secret is in the firmware image, and passwords are never written to the log or shown by `SHOW`.
- At boot the firmware reads the stored settings. If the required ones are all there, they win entirely.
- **Otherwise, the change‑over fallback:** a build with the gitignored `secrets.h` uses its compiled‑in settings ([firmware-overview §2](firmware-overview.md#2-configuration)). Such a build holds every listed phone's password, so it stays on the machine that built it and is never shared or published. `secrets.h` is optional: the image builds without it, and that is the image to publish.
- **With neither,** the phone skips Wi‑Fi and SIP, the phone button does nothing, and the light blinks white once a second until it's set up ([FR-PHN-022](../../Requirements/domain/phone-device.md#7-setup)).

## 4. Browser side

- Web Serial in Chrome and Edge on desktop. The setup page explains the serial‑terminal route for other browsers.
- Web Serial needs a secure context: HTTPS, or `http://localhost` during development. Plain HTTP from a LAN address doesn't work ([web-app.md](../frontend/web-app.md)).
- The page is part of the parent web app ([web-app.md](../frontend/web-app.md)) and needs a signed‑in parent who owns the phone.
- **Opening the port restarts the phone** (seen in Chrome on Windows with the CH343 board): Chrome raises DTR/RTS on open, and the board's USB‑serial bridge wires them to reset and boot mode. An idle phone is back in about a second; a call in progress drops, so the page warns before connecting. Right after opening, the page sets both signals low (`setSignals`), then sends `SETUP` once a second until it gets an answer, for up to 15 s, which covers a phone that restarts anyway.
- The page sends `SETUP`, reads `SHOW` to see what's set, sends the changed keys with `SET`, then `COMMIT`. On any `ERR` it sends `ABORT` and shows the reason.
- **What it sends** (`lib/phoneSetup.ts`): the Wi‑Fi name if changed; the Wi‑Fi password if typed (required when the name changes, unless "Open network", which clears it); `wifi_tx_dbm` and `keypad` only if the parent changed them; `sip_host` and `sip_port` if they differ from the server's (`GET /api/sip-server`: `SIP_HOST`, else `PUBLIC_URL`'s host, and `SIP_PORT`, default 5060).
- **The login:** a phone that already reports this number as `sip_user` with a password set keeps it, so changing Wi‑Fi doesn't swap passwords. Otherwise, or when the parent asks, the page issues fresh credentials (`POST /api/accounts/{number}/credentials`) just before sending them; if the save then fails, the next try issues new ones again, since the old password stopped working.
- **Before saving,** the page sends `SETUP` again, because the session may have ended by itself while the parent typed. Leaving the page sends `ABORT` and closes the port, so the phone's log resumes at once.
- **Erase** sends `CLEAR` after a confirm. Without Web Serial or a secure context, the page says what's needed and describes the terminal route.

## 5. Tests

- **Bench, 2026‑11‑19, phone 3 (`0B23` handset):** each `ERR` path (command before `SETUP`, unknown key, out‑of‑range number, disallowed character, bad percent‑encoding, `cert`, `CSR`, `COMMIT` with a required key missing). The log was silent while the session was open and resumed after `ABORT`. A blank phone on an image built without `secrets.h` waited for setup, was set up with `Tools/phone_setup.py`, restarted and registered. `CLEAR` returned a `secrets.h` build to its fallback.
- **Web Serial, 2026‑11‑19:** `Tools/web_serial_setup.html`, a bench page served from `http://localhost`, connected in Chrome, rode out the restart on open, and disconnected and reconnected cleanly. It is the reference for the web app's setup page.
- **Web app, unit (`serial.test.ts`, `phoneSetup.test.ts`):** riding out a restart (boot lines skipped, `SETUP` resent); a timed‑out wait leaves no stale waiter; `SHOW` parsing and percent‑coding; `ERR` reasons; passwords masked in the trace; which keys are sent and when a new login is issued.
- **Web app, browser (2026‑11‑19, Playwright with a simulated Web Serial phone):** a blank phone set up with Wi‑Fi and a fresh login; the Wi‑Fi password appeared in no request to the server; a second visit kept the login and sent only the changed board settings; a refused value showed the phone's reason and sent `ABORT`. **Not yet tried against a real phone** (the serial port is reachable only from Chrome on Windows).
- **`Tools/phone_setup.py`** drives the protocol: `--show`, `--clear`, or any of `--ssid`, `--wifi-pass`, `--host`, `--port`, `--user`, `--sip-pass`, `--tx-dbm`, `--keypad`. Passwords given without a value are prompted for.
- **To do:** host‑side unit tests for the line parser and percent‑decoding.
