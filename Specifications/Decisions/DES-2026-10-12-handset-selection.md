# DES-2026-10-12: Handset Selection and the AGC Gain Ceiling

## Status
Current

## Context
The AB13X (`001F:0B21`) mic picks up a Wi‑Fi growl. An inline 5 V EMI filter helped (−35…−39 → −51…−57 dBFS between words) but didn't remove it. After the filter, the AGC's gain limit was raised from +15 to +28 dB: speech got 8–11 dB louder, but in a silent call the growl bursts counted as speech and went out at about −25 dBFS, as loud as speech. A second model (`001F:0B23`) arrived.

## Findings
Back‑to‑back silent calls, same room:

| Handset | Raw background | Sent to far end |
|---|---|---|
| AB13X, filtered | −64…−65 dBFS, bursts to −33 | −25 dBFS at +28 dB |
| `0B23`, filtered | −78…−79 | about −74 |
| `0B23`, unfiltered | −81…−82 | about −76 |

The `0B23`'s mic is about 7 dB more sensitive, and in a listening test it sounded clearly better at the far end.

## Decision
- **Prefer the `0B23` handset.** It needs no EMI filter.
- Keep supporting both: pick a 16‑bit format from any alt setting, mix a stereo mic to mono, find buttons from the HID report descriptor.
- **The AGC's gain ceiling follows the handset's background:** at most enough to lift the background to −50 dBFS, clamped to +15…+28 dB. The AB13X is held near +15 dB; the `0B23` may use up to +28 dB.

## Consequences
- A child on the AB13X stays quieter than the −20 dBFS target, so [FR-PHN-012](../Requirements/domain/phone-device.md#4-sound) is `partial` for that handset.
- See [audio-pipeline §4](../Design/phone-client/audio-pipeline.md#4-outgoing-level-agc).
