# SIP User Agent (DS-PHN-003)

> **Realises:** [FR-CAL-005](../../Requirements/domain/calling.md#2-incoming-calls), [FR-CAL-014](../../Requirements/domain/calling.md#35-call-progress), [FR-CAL-015](../../Requirements/domain/calling.md#35-call-progress), [FR-CAL-018](../../Requirements/domain/calling.md#5-established-calls), [FR-CAL-019](../../Requirements/domain/calling.md#5-established-calls), [FR-CAL-020](../../Requirements/domain/calling.md#5-established-calls), [FR-PHN-016](../../Requirements/domain/phone-device.md#6-connectivity), [FR-PHN-017](../../Requirements/domain/phone-device.md#6-connectivity), [FR-PHN-018](../../Requirements/domain/phone-device.md#6-connectivity), [FR-SEC-008](../../Requirements/domain/security-and-privacy.md#2-exposure), [FR-SEC-010](../../Requirements/domain/security-and-privacy.md#3-privacy-of-calls)
>
> **Decision basis:** [ADR-004 Custom SIP user agent](../../Decisions/ADR-004-custom-sip-user-agent.md)

A small SIP user agent over UDP (`sip.c`, `sip_msg.c`, `digest.c`, `wifi.c`), with just what ChalkPhone needs: register, receive a call, make a call, end a call. One task owns all SIP state; other tasks post events to it.

## 1. Network

- Wi‑Fi station mode; reconnects on its own after a drop, with a retry timer.
- Scans all channels and joins the **strongest** access point with the SSID. ESP‑IDF's default fast scan joins the first one heard, which on a mesh can be a distant node: one phone landed at −63 and −71 dBm with 7 % of incoming audio lost or late, against −33 dBm after this change.
- Wi‑Fi TX power is capped per phone (default 8 dBm) to limit the handset growl ([handsets §4.1](../../Architecture/hardware/handsets.md#41-wifi-growl-ab13x)); too low for a distant access point makes the audio choppy.
- On Wi‑Fi up, the SIP task gets the local IP and registers. On Wi‑Fi down, it goes `OFFLINE`.

## 2. Registration

| State | Meaning | LED |
|---|---|---|
| `OFFLINE` | no network | dim red |
| `REGISTERING` | REGISTER in flight or waiting to retry | amber |
| `REGISTERED` | ready | green |
| `FAILED` | server refused (bad password, forbidden) | magenta |

- REGISTER with digest auth (MD5, `qop=auth`): first request unauthenticated, answer the 401 challenge.
- Requests 300 s; re‑registers at about 80 % of what the server grants.
- Transaction retransmits per RFC 3261: T1 500 ms, T2 4 s, give up at 32 s.
- Failed or unanswered register: backoff from 5 s to 60 s. After a refusal: retry every 60 s.
- Answers the server's OPTIONS keepalives (Asterisk `qualify_frequency` 30 s).

Evidence for [FR-PHN-017](../../Requirements/domain/phone-device.md#6-connectivity): 11.5 h overnight (2026‑10‑04), 166 refreshes, no failures, Asterisk showed the phone `Avail` at every 5‑minute check, keepalive round trip median 83 ms.

## 3. Calls

Call states: `IDLE`, `RINGING` (incoming), `CALLING` (outgoing, far end not ringing yet), `RINGBACK` (far end ringing), `ACTIVE`.

**Incoming:**
1. INVITE → `180 Ringing`, state `RINGING`; the ring plays and the LED flashes blue.
2. Answer → `200 OK` with our SDP (the first codec we share with the offer, in our preference order), wait for ACK.
3. CANCEL before answer → `200` to the CANCEL, `487` to the INVITE, back to `IDLE` ([FR-CAL-005](../../Requirements/domain/calling.md#2-incoming-calls)).
4. A safety timeout ends a call that rings for 90 s.

**Outgoing:**
1. INVITE with an SDP offer: G.722, PCMU, PCMA, `ptime:20`. No `telephone-event`, because the phone doesn't send DTMF.
2. 401/407 → ACK, resend with digest auth.
3. `180`/`183` → `RINGBACK` (local NZ ringback; early media if the server sends it).
4. `200` → ACK, `ACTIVE`.
5. A final failure (4xx/5xx/6xx) → ACK, `IDLE` with the status; the UI plays the busy tone ([FR-CAL-014](../../Requirements/domain/calling.md#35-call-progress)).
6. Abandon before answer → CANCEL ([FR-CAL-015](../../Requirements/domain/calling.md#35-call-progress)). A late `200` to a cancelled INVITE is ACKed and BYEd.
7. Unanswered for 120 s → CANCEL (Asterisk's own `Dial` gives up at 30 s).

**Ending:** BYE either way; route set and Contact are taken from the dialog ([FR-CAL-018](../../Requirements/domain/calling.md#5-established-calls)).

**Lingering transactions:** a finished call's record stays briefly to absorb delayed server replies, but it doesn't block a new call. Before 2026‑10‑25 it refused new calls for 32 s.

## 4. Internet-facing changes

For an internet‑facing server ([ADR-007](../../Decisions/ADR-007-internet-facing-mutual-tls.md)), not built yet:

1. **SIP over TLS over TCP** with `esp-tls`/mbedTLS: frame messages by `Content-Length`, reconnect with backoff and re‑register after every reconnect, `transport=tls` in `Via` and `Contact`.
2. **Client certificate** (ECDSA P‑256) and key from NVS ([FR-SEC-008](../../Requirements/domain/security-and-privacy.md#2-exposure)). Verify the server against ISRG Root X1/X2 and check the hostname.
3. **SNTP before the first TLS connection**, because certificate checks need the date.
4. **CRLF keepalive** every ~30 s (RFC 5626) to hold the home router's NAT mapping and the connection.
5. **Settings in NVS:** server hostname, port, account, password, certificate ([FR-PHN-018](../../Requirements/domain/phone-device.md#6-connectivity)).
6. **SRTP (SDES)**, AES_CM_128_HMAC_SHA1_80, on the S3's AES/SHA hardware ([FR-SEC-010](../../Requirements/domain/security-and-privacy.md#3-privacy-of-calls)).
7. **Memory:** about 40–50 KB per TLS session. Fine with PSRAM, but enabling PSRAM breaks keypad layout 1 (its pins 35–37 are the PSRAM bus; [board §3](../../Architecture/hardware/board.md#3-keypad-wiring)). Either fit TLS in internal RAM next to USB audio, or rewire those phones *(TBD)*.

## 5. Tests

None automated yet. `sip_msg.c` (header and parameter parsing) and `digest.c` are pure functions and the first candidates for host‑side unit tests. Interop is checked by hand against Asterisk and Linphone.
