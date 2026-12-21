# ADR-013: Phones Are Set Up from the Browser over USB

## Status
Accepted (2026-10-30)

## Context
The first phones had the Wi‑Fi, server and SIP account compiled into the firmware. That can't scale past the owner's own phones: parents won't install a toolchain, and one build per phone is unmanageable. An internet‑facing server also needs a client certificate on every phone ([ADR-007](ADR-007-internet-facing-mutual-tls.md)).

## Decision
- **One firmware image for every phone.** Wi‑Fi, server, account and certificate are settings kept on the device.
- **Settings arrive over the USB serial line**, as a documented, line‑based block. The firmware doesn't care what sends it.
- **The parent web app sends them** from a desktop browser using Web Serial (Chrome, Edge), so parents install nothing. A self‑hoster can use any serial terminal instead.
- **The Wi‑Fi password stays in the browser.** The parent types it on the setup page; the browser adds it to the settings block and never sends it to the server.
- **The phone makes its own TLS key** (internet‑facing servers). It sends a certificate request over serial; the browser passes it to the server for signing and returns the certificate. The private key never leaves the phone.
- **Signing uses an issuing CA held by the server**, below a root CA whose key stays offline. Mutual TLS is the gate, not the identity: a certificate alone still needs the account's SIP password ([tls-and-srtp.md](../Design/backend/tls-and-srtp.md)).

## Alternatives

| Option | Why not |
|---|---|
| Compile settings in (the first phones) | A toolchain and a build per phone |
| Wi‑Fi soft‑AP with a captive portal | No computer needed, but more firmware, and the Wi‑Fi password passes through a page the phone serves; deferred |
| BLE setup from a mobile app | Needs a native app |
| Server makes the key and ships it in a file ([FR-SEC-012](../Requirements/domain/security-and-privacy.md#4-provisioning-secrets) style) | The key exists outside the phone |
| Root CA signs every device offline | Doesn't work for a hosted service that other families use |

## Consequences
- Firmware gains a settings reader on the USB serial console, and NVS storage for the settings and key ([device-setup.md](../Design/phone-client/device-setup.md)).
- Settings and the key sit in plain NVS. The phone is a DIY device, so physical attacks are out of scope; disabling the account is the remedy for a lost phone.
- Setup needs a desktop browser with Web Serial; Safari and Firefox users fall back to a serial terminal.
- Flashing firmware from the browser (ESP Web Tools) fits the same page later.
- [FR-SEC-013](../Requirements/domain/security-and-privacy.md#4-provisioning-secrets) now names the **root** CA key; an issuing CA key lives on the server.
