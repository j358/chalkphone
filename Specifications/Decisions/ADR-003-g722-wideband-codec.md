# ADR-003: G.722 Wideband, G.711 Fallback

## Status
Accepted (2026-10-02), implemented (F2b, 2026-10-04)

## Context
The handset runs at 48 kHz only. A listening test (2026‑10‑02, live mic → earpiece loopback on the S3) compared direct 48 kHz, a round trip via 16 kHz, and via 8 kHz: 48 and 16 kHz sounded the same; 8 kHz was clearly worse. The handset's own audio stops somewhere below 8 kHz. Opus and G.722 are the 16 kHz options.

## Decision
**G.722** (16 kHz, 64 kbit/s) preferred, **G.711 µ‑law and A‑law** offered as fallback.

## Alternatives
- **Opus:** better at low bitrates, but much heavier on the ESP32‑S3 and bandwidth isn't a constraint.
- **G.711 only:** universal but measurably worse on this handset.

## Consequences
- G.722 is small: a public‑domain fixed‑point ITU implementation, bit‑exact with ffmpeg. CPU for the whole pipeline is 5.4–6.1 ms per 20 ms frame.
- Asterisk passes G.722 through with no transcoding.
- Every SIP device can still connect via G.711.
- 48 kHz is ÷3 of 16 kHz and ÷6 of 8 kHz, so rate conversion is a simple filter‑and‑decimate.
