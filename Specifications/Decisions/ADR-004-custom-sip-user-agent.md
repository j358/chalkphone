# ADR-004: A Small Custom SIP User Agent on ESP-IDF

## Status
Accepted (2026-10-03), implemented (2026-10-04 to 2026-10-25)

## Context
The phone firmware needs SIP. Espressif's ESP‑ADF SIP library is a closed binary tied to ADF. Other open‑source ESP32 SIP libraries are small and partial.

## Decision
Write **our own small SIP user agent** on ESP‑IDF with only the features ChalkPhone needs: REGISTER with digest auth, receive and make calls, CANCEL, BYE, OPTIONS keepalive answers.

## Consequences
- We control the code and can fit it around USB audio's memory and timing needs.
- The server and network are both ours, so interop is needed with one server (Asterisk), not the whole SIP world. Linphone is the second test peer.
- An internet‑facing server adds TLS, SRTP and NVS settings to the same code ([sip-user-agent §4](../Design/phone-client/sip-user-agent.md#4-internet-facing-changes)).
- Message parsing and digest auth are pure functions that should get host‑side unit tests.
