# SIP User Agent (DS-PHN-003)

> **Realises:** [FR-CAL-005](../../Requirements/domain/calling.md#2-incoming-calls), [FR-CAL-014](../../Requirements/domain/calling.md#35-call-progress), [FR-CAL-015](../../Requirements/domain/calling.md#35-call-progress), [FR-CAL-018](../../Requirements/domain/calling.md#5-established-calls), [FR-CAL-019](../../Requirements/domain/calling.md#5-established-calls), [FR-CAL-020](../../Requirements/domain/calling.md#5-established-calls), [FR-PHN-016](../../Requirements/domain/phone-device.md#6-connectivity), [FR-PHN-017](../../Requirements/domain/phone-device.md#6-connectivity), [FR-PHN-018](../../Requirements/domain/phone-device.md#6-connectivity), [FR-SEC-008](../../Requirements/domain/security-and-privacy.md#2-exposure), [FR-SEC-010](../../Requirements/domain/security-and-privacy.md#3-privacy-of-calls), [FR-CAL-026](../../Requirements/domain/calling.md#36-missed-calls), [FR-CAL-027](../../Requirements/domain/calling.md#36-missed-calls), [FR-PHN-029](../../Requirements/domain/phone-device.md#7-setup)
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
- Every request and response carries `User-Agent: ChalkPhone/<firmware version>`, the version `SETUP` reports ([device-setup §5](device-setup.md#5-installing-firmware)). Asterisk keeps the REGISTER's in `ps_contacts.user_agent`, and the management API reads the version from there ([FR-PHN-029](../../Requirements/domain/phone-device.md#7-setup)). The version keeps only `[0-9A-Za-z._-]`, at most 32 characters, else `unknown`.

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
3. `180`/`183` → `RINGBACK` (local NZ ringback; early media if the server sends it). When the phone dialled `missed`, it takes the real number from `P-Asserted-Identity` on the `200` (or the `18x` if no `200` comes) and saves it as the redial target; with none, the old target stays ([call-controls §2](call-controls.md#2-long-press-redial)).
4. `200` → ACK, `ACTIVE`.
5. A final failure (4xx/5xx/6xx) → ACK, `IDLE` with the status; the UI plays the busy tone ([FR-CAL-014](../../Requirements/domain/calling.md#35-call-progress)).
6. Abandon before answer → CANCEL ([FR-CAL-015](../../Requirements/domain/calling.md#35-call-progress)). A late `200` to a cancelled INVITE is ACKed and BYEd.
7. Unanswered for 120 s → CANCEL (Asterisk's own `Dial` gives up at 30 s).

**Ending:** BYE either way; route set and Contact are taken from the dialog ([FR-CAL-018](../../Requirements/domain/calling.md#5-established-calls)).

**Lingering transactions:** a finished call's record stays briefly to absorb delayed server replies, but it doesn't block a new call. Before 2026‑10‑25 it refused new calls for 32 s.

## 4. Internet-facing changes

For an internet‑facing server ([ADR-007](../../Decisions/ADR-007-internet-facing-mutual-tls.md)). **Built and tested on the bench against an internet‑mode test server (2026‑12‑23)**: items 1–6, below.

1. **SIP over TLS over TCP** with `esp-tls`/mbedTLS: frame messages by `Content-Length`, reconnect with backoff and re‑register after every reconnect, `transport=tls` in `Via` and `Contact`.
2. **Client certificate** (ECDSA P‑384 by default, or P‑256) and key from NVS ([FR-SEC-008](../../Requirements/domain/security-and-privacy.md#2-exposure)), presented when stored (`identity.c`). With a stored ChalkPhone root (`SET ca`) the server must chain to it and its certificate must name `sip_host`, resolved by DNS each connect, or an IP matching an IP SAN ([tls-and-srtp §3](../backend/tls-and-srtp.md#3-pki)). Without a root: public CAs, or on a test build (`CHALKPHONE_SIP_TLS_INSECURE`) no check. The key and certificate come from `CSR` and `SET cert` at setup ([device-setup](device-setup.md)).
3. **SNTP before the first TLS connection**, because certificate checks need the date (`MBEDTLS_HAVE_TIME_DATE`). The server is `menuconfig`'s `CHALKPHONE_SNTP_SERVER` (`pool.ntp.org`); a phone with a root waits for the time before it connects, and retries with backoff.
4. **CRLF keepalive** after 30 s without sending (RFC 5626) to hold the home router's NAT mapping. Asterisk doesn't answer it with a CRLF, so it isn't a liveness check: a dead connection shows as a failed write or an unanswered REGISTER refresh, and either drops it and re‑registers on a new one. **A dropped connection ends any call** locally: the dialog's messages went down that connection and can't follow it to a new one (bench `DROP`).
5. **Settings in NVS:** server hostname, port, account, password, certificate ([FR-PHN-018](../../Requirements/domain/phone-device.md#6-connectivity)).
6. **SRTP (SDES)**, AES_CM_128_HMAC_SHA1_80, on the S3's AES/SHA hardware through mbedTLS (`srtp.c`, RFC 3711 with a 64‑packet replay window) ([FR-SEC-010](../../Requirements/domain/security-and-privacy.md#3-privacy-of-calls)). Required when the phone has TLS and a certificate (an internet‑mode server): it offers only `RTP/SAVP` with `a=crypto:1`, refuses an offer or answer without SRTP (488 / BYE), and makes a fresh key for every call. Otherwise it still accepts an SRTP offer. A packet that fails its tag or replays is dropped before decoding. No RTCP.
7. **Memory:** enabling PSRAM breaks keypad layout 1 (its pins 35–37 are the PSRAM bus; [board §3](../../Architecture/hardware/board.md#3-keypad-wiring)), so TLS has to fit in internal RAM or those phones get rewired. **Measured 2026‑11‑21** with the TLS spike (`spike.c`, menuconfig → ChalkPhone → Spikes) on phone 1, PSRAM off, mbedTLS defaults (16 KB in, 4 KB out record buffers, no dynamic buffers), TLS 1.2 ECDHE‑ECDSA P‑256 to a test server's 5061, server not verified, no client certificate:

   | Internal RAM | Free | Lowest since boot | Largest block |
   |---|---|---|---|
   | Running, idle, no TLS | 78.9 KB | | 31.7 KB |
   | TLS session open | 52.1 KB (**27 KB per session**) | | 31.7 KB |
   | TLS handshake | | 45.1 KB (**about 31 KB peak**) | |
   | TLS open, in a G.722 call | 49.8–51.9 KB | 44.7 KB | 31.7 KB |

   A call itself costs only about 2 KB of heap (audio buffers are static). One session fits with about 45 KB to spare, so PSRAM isn't needed for TLS. Still to measure: a handshake *during* a call (a reconnect), the client certificate and key (mutual TLS), and the real UA's TCP framing buffer. The largest free block (31.7 KB) is the tighter limit than the total: the 16 KB receive buffer must be contiguous. `CONFIG_MBEDTLS_DYNAMIC_BUFFER` or a smaller `SSL_IN_CONTENT_LEN` would cut the per‑session cost if it gets tight.

   **The real UA over TLS (phone 1, after the spike):** registered and idle, 48.4 KB free (lowest since boot 38.7 KB). During bench calls the lowest point dipped to about 25 KB, briefly, at call ends; free memory returned to about 48 KB afterwards (no leak). The same calls over UDP bottomed out at 56.9 KB. Client certificates and SRTP will add to this, so dynamic buffers come before mutual TLS.

   **P‑256 against P‑384 (phone 3, PSRAM off, 2026‑12‑23):** the S3 has no ECC hardware, so P‑384 runs in software. TCP connect plus handshake, 5 runs each: P‑256 chain and key 1005–1063 ms; P‑384 CAs with a P‑256 phone key 1625–1667 ms; all P‑384 1653–1748 ms. Lowest RAM during the handshake about 42–44 KB in all three, idle 54 KB, registration about 320 ms after TLS is up, SRTP calls the same. So P‑384 costs about 0.6 s per handshake, which happens at power‑on and on reconnect, never per call. Right after a server restart the first handshake once took 5.4–7.4 s (server warm‑up).

   **Mutual TLS and SRTP (phone 3, PSRAM off, 2026‑12‑22/23):** with mbedTLS defaults, mutual TLS idle left 32.4 KB free (lowest 25.9 KB, largest block 21.5 KB). With `CONFIG_MBEDTLS_DYNAMIC_BUFFER` (plus freeing the config data and CA after the handshake, `sdkconfig.defaults`): idle 55.2 KB (lowest 44.9 KB, largest block 31.7 KB); in an SRTP call 52.3 KB (lowest 44.6 KB).

## 5. Notifications from the server

*Built and tested on a phone against the live server, 2026‑12‑30 ([ADR-019](../../Decisions/ADR-019-server-notifies-phones-over-sip.md)).*

- **A NOTIFY is handled like OPTIONS:** answered statelessly in the request switch, with no transaction kept. Handling is idempotent, so a retransmission over UDP just gets another `200`. `Allow` gains `NOTIFY`.
- **Accept it only from the phone's own server, addressed to the phone.** Otherwise answer `403` and change nothing.
  - **Over TLS** it must arrive on the one registered connection, which mutual TLS already proves is the server. Stray UDP is already dropped.
  - **Over UDP** (home network) its source address must be the resolved server address.
  - **Addressed to the phone** means the user part of the Request‑URI or `To` is the phone's number. The host is a private address, so only the user part is checked.
- **Body:** at most 512 bytes, or `413` and nothing changes.
- **No `Event` header:** `400` (RFC 6665).
- **`Event: message-summary`** (RFC 3842): read `Messages-Waiting` and `Message-Account` (a URI such as `sip:<number>-missed@<server>`, [asterisk §4.1](../backend/asterisk.md#41-notifications-to-phones)), then answer `200`. A NOTIFY without `Message-Account` is ignored. The user part of the account says which mailbox it is:
  - `<number>-missed`: the missed‑call flag ([call-controls §2](call-controls.md#2-long-press-redial)).
  - `<number>-voicemail`: allocated, ignored until voicemail exists.
- **`Event: x-chalkphone`:** a `text/plain` body of `key: value` lines, led by `v: 1`, then `200`. A body with any other `v` still gets `200` but is ignored, so a newer server never sees errors from older phones. Each NOTIFY is a full snapshot. Unknown keys are ignored. The allocated keys (`quiet`, `set.<setting>`, `firmware`) are ignored until their features exist. A `set.` key outside the allow‑list is ignored, and a secret is never accepted.
- **Any other event:** `489 Bad Event`.
- **Lost while disconnected:** a NOTIFY sent while TLS is down is lost, which is why both kinds are resent on registration (below).
- **Delivery after an outage:** Asterisk resends message‑waiting state when the phone registers, and the web service resends `x-chalkphone` after each new registration. So the phone keeps no notification state of its own across a reboot.

## 6. Tests

**Internet mode, bench (2026‑12‑23, phone 3 against the internet‑mode test server):** `Tools/srtp_echo_peer.py` registers as the second phone over mutual TLS, answers or places SRTP calls and echoes the audio; Asterisk decrypts and re‑encrypts each leg. Phone → peer: 466 SRTP packets, none refused, and the phone's 1 kHz bursts heard in the peer's decrypted audio. Round trip (`TONE n rx`): every burst back in the phone's decrypted audio, 145–195 ms, −6.2 dBFS, purity 38 dB, none refused. Both directions of call setup. `DROP` mid‑call: the call ended, the phone re‑registered in 6 s. The key derivation of the peer's SRTP matches RFC 3711 B.3.

Otherwise none automated yet. `sip_msg.c` (header and parameter parsing) and `digest.c` are pure functions and the first candidates for host‑side unit tests. Interop is checked by hand against Asterisk and Linphone.
