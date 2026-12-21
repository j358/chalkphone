# Audio Pipeline (DS-PHN-002)

> **Realises:** [FR-CAL-013](../../Requirements/domain/calling.md#35-call-progress), [FR-CAL-019](../../Requirements/domain/calling.md#5-established-calls), [FR-CAL-020](../../Requirements/domain/calling.md#5-established-calls), [FR-PHN-008](../../Requirements/domain/phone-device.md#3-keypad), [FR-PHN-011](../../Requirements/domain/phone-device.md#4-sound), [FR-PHN-012](../../Requirements/domain/phone-device.md#4-sound), [FR-PHN-013](../../Requirements/domain/phone-device.md#4-sound)
>
> **Decision basis:** [ADR-003 G.722 wideband](../../Decisions/ADR-003-g722-wideband-codec.md)

Audio between the handset (48 kHz) and RTP (16 kHz G.722 or 8 kHz G.711), plus the tones the phone plays itself. One task (`audio.c`) runs it in 20 ms frames.

## 1. Paths

```text
mic 48 kHz ─► mono ─► decimate ÷3 (÷6) ─► high-pass 250 Hz ─► AGC ─► encode ─► RTP out
                                                                     G.722 / PCMU / PCMA

RTP in ─► jitter buffer ─► decode ─► interpolate ×3 (×6) ─► mix tones ─► stereo ─► earpiece 48 kHz
```

## 2. Rate conversion

- 48 kHz is an exact multiple of both codec rates, so a filter‑and‑decimate (and zero‑stuff‑and‑filter for the speaker) works without a general resampler.
- 96‑tap float FIR (a multiple of both factors 3 and 6). About 2.0 ms per 20 ms frame for the round trip, optimised at 240 MHz.

## 3. Codecs

| Payload type | Codec | Rate | Notes |
|---|---|---|---|
| 9 | G.722 | 16 kHz audio, 8 kHz RTP clock (RFC 3551 quirk) | Public‑domain fixed‑point ITU algorithm; **bit‑exact with ffmpeg** on a 6 s test signal |
| 0 | G.711 µ‑law (PCMU) | 8 kHz | Fallback |
| 8 | G.711 A‑law (PCMA) | 8 kHz | Fallback |

Preference order in the SDP offer: G.722, PCMU, PCMA ([sip-user-agent.md](sip-user-agent.md#3-calls)). Asterisk passes G.722 through with no transcoding. Both 64 kbit/s codecs give 160 B of payload per 20 ms.

**CPU:** 5.4–6.1 ms of each 20 ms frame for rate conversion, G.722, high‑pass and AGC together.

## 4. Outgoing level (AGC)

`agc.c`, after a 250 Hz high‑pass that removes most of the Wi‑Fi growl's energy:

| Parameter | Value |
|---|---|
| Target speech level | −20 dBFS RMS |
| Gain ramps | up +5 dB/s, down −25 dB/s |
| Limiter ceiling | 30000 of 32767 (no clipping) |
| Speech detector | frame ≥ 9 dB above the background estimate and above −55 dBFS |
| Pause gate | fades pauses by up to 10 dB after a 200 ms hangover |
| **Gain ceiling** | enough to lift the background to −50 dBFS, clamped to **+15 … +28 dB** |

The background‑following ceiling (2026‑10‑12) lets the quiet `0B23` use up to +28 dB (it needs about +12), and holds the AB13X near +15 dB so its growl doesn't fill pauses. The trade‑off: a child on the AB13X stays quieter than −20 dBFS, so [FR-PHN-012](../../Requirements/domain/phone-device.md#4-sound) is `partial` for that handset. If more level is ever wanted, try the handset's own mic volume (feature unit 5) at 100 %.

## 5. Jitter buffer and clock drift

- A 4096‑sample ring (256 ms at 16 kHz), indexed by RTP timestamp.
- **60 ms playout target.** Five late packets in a row trigger a resync.
- The handset's clock (+178 ppm measured) and the far end's differ, so the buffer drops or repeats a sample now and then to hold the target.
- If dropouts become noticeable, raise the target to about 100 ms or make it adaptive. One call (2026‑10‑04) lost about 0.5 s to network delay spikes.

## 6. Tones

| Tone | Signal | Level (per tone) | FR |
|---|---|---|---|
| Ring (incoming) | Square wave warbling between 1000 and 1250 Hz at 20 Hz (25 ms each), in the NZ cadence 0.4 on, 0.2 off, 0.4 on, 2.0 off. Builds up one step per ring (3 s): −18, −12, −6 dB, then full scale from the fourth ring. The handset volume is set to 100 % while ringing and restored after; `+`/`−` during the ring set it to the kid's volume instead | 4096 → 32767 | FR-PHN-011 |
| Ringback (outgoing) | NZ 400+450 Hz in the same cadence | 2500 | FR-CAL-013 |
| Busy | 400 Hz, 0.5 on, 0.5 off, for 3 s | 5000 | FR-CAL-012, FR-CAL-014 |
| Call ended | Three falling pips, 880, 660 then 440 Hz, 150 ms each with 100 ms gaps (0.75 s) | 5000 | FR-CAL-023 |
| Key | The key's DTMF pair for 120 ms, mixed over whatever is playing | 3000 | FR-PHN-008 |

Typing a new number cuts the previous call's busy or call‑ended tone short.

**Why the ring isn't the NZ 400+450 Hz pair:** there's no ringer, so the earpiece rings, and its small speaker is far louder at 1–2 kHz than at 400/450 Hz, where the ear is also less sensitive. Overdriving 400/450 Hz into clipping was tried first and wasn't loud enough. A full‑scale square wave carries the most power a 16‑bit signal can ([handsets §4](../../Architecture/hardware/handsets.md#4-audio-quality)).

**Why it builds up:** that level is meant for a handset lying on a table. A kid may lift the handset to their ear before answering, so the first ring is 18 dB down and full scale arrives only from the fourth ring (about 9 s in). The steps are a starting point, not yet measured at the ear.

## 7. Tests

None automated yet. Candidates for the unit tier, all pure functions: `rate_convert` (frequency response), `g722` (bit‑exact vectors, as done against ffmpeg), `g711`, `agc` (level and ceiling on recorded call samples), `jitter` (reorder, loss, drift).
