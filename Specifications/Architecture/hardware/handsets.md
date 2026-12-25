# USB Handsets

> **Related:** [board.md](board.md), [Design: usb-handset](../../Design/phone-client/usb-handset.md), [Phone Device requirements](../../Requirements/domain/phone-device.md)

Measured facts about the retro USB‑C handsets ChalkPhone uses. These are observations of hardware we don't control; the firmware design that copes with them is in [usb-handset.md](../../Design/phone-client/usb-handset.md). Tested on Windows 11 and on the ESP32‑S3 with the probe in [`Tools/spikes/usb-probe`](../../../Tools/spikes/usb-probe) (descriptor dump: `handset-probe.log`).

**Preferred handset: `001F:0B23`.** It is about 15 dB quieter than the AB13X and sounds clearly better at the far end ([DES-2026-10-12](../../Decisions/DES-2026-10-12-handset-selection.md)).

## 1. Model `001F:0B21` (AB13X)

| Item | Value |
|---|---|
| USB ID | `001F:0B21`, firmware revision 2.00, Full‑Speed (12 Mbps) |
| Chip | "AB13X USB Audio" (manufacturer "Generic"), likely a Bluetrum AB13x |
| Power | Bus‑powered, declares **100 mA** max. Draws **about 20 mA idle, about 30 mA on a full‑scale ring** ([§4.2](#42-current-draw-ab13x)); an earlier estimate was 40–60 mA |
| Interface 0 (audio control) | USB audio **1.0**. Speaker: USB stream → feature unit 2 → speaker. Mic: microphone → feature unit 5 → USB stream. **Both feature units support mute and volume.** |
| Interface 1 (speaker) | Alt 1: 16‑bit **stereo**, **48 kHz only**. Isochronous OUT `0x03` (adaptive), max packet 384 B. **The earpiece plays only the left channel.** |
| Interface 2 (microphone) | Alt 1: 16‑bit **mono**, **48 kHz only**. Isochronous IN `0x83` (asynchronous), max packet 208 B |
| Interface 3 (buttons) | HID Consumer Control. Interrupt IN `0x82`. One‑byte report, one bit per button |

Buttons, from the handset's report descriptor (`05 0C 09 01 A1 01 … 75 01 95 08 81 42 C0`):

| Bit | Usage | Physical button |
|---|---|---|
| 0–2 | `0x1E` (placeholder) | none |
| 3 | `0xB7` Stop | none |
| 4 (`0x10`) | `0xCD` **Play/Pause** | **phone button** |
| 5 | `0xE2` Mute | none |
| 6 (`0x40`) | `0xE9` **Volume Up** | **+** |
| 7 (`0x80`) | `0xEA` **Volume Down** | **−** |

Windows lists the usages in reverse bit order; go by the descriptor.

## 2. Model `001F:0B23`

Same vendor ID, slightly different hardware (tested 2026‑10‑12):

- **Earpiece:** two alt settings, 24‑bit stereo first, then 16‑bit stereo; 44.1 and 48 kHz.
- **Mic:** **stereo** 16‑bit, 44.1 or 48 kHz, the same signal on both channels.
- **Buttons:** interrupt IN `0x85` (32 B). 47‑byte report descriptor `05 0C 09 01 A1 01 85 01 … 09 CD 09 E9 09 EA 09 CF 09 40 09 B5 09 B6 09 E2 95 08 75 01 81 02 05 0B 95 01 09 21 81 02 95 07 81 05 C0`. Reports are 3 bytes: report ID `01`, then Play/Pause (phone) bit 0, Volume Up bit 1, Volume Down bit 2; the third byte's bit 0 is Telephony Flash. The phone button sends `01 01 00` while pressed, `01 00 00` on release.
- **Audio:** the mic is much more sensitive. Speech arrives at about −26 dBFS raw, about 7 dB above the AB13X's adult level. Background about −76 to −79 dBFS.

## 2a. Model `12d1:3a07` (Huawei vendor ID)

Tested 2026‑11‑04; works with no firmware change:

- **Earpiece** 2 ch and **mic** 1 ch, 16‑bit, **48 kHz only**, so the firmware sends no sample‑rate request.
- **Buttons:** two‑byte reports, no report ID. Bit 2 Play/Pause and bit 10 Telephony Flash are both the phone button; bits 8 and 9 are + and −. Bits 0–1 and 3–7 (track skip, mute, stop, app controls) are ignored. *Not yet verified by pressing the buttons in a logged test.*
- The firmware logs every new handset's HID report descriptor, each changed raw button report, and the audio format it picked, so a new model can be checked from one boot log.

## 3. Button behaviour

Tested 2026‑10‑01 on the AB13X:

- **Phone button:** sends "pressed" when pushed and "released" when let go, so firmware can time long presses.
- **+ / −:** each tap sends press then release immediately. Held, the chip repeats the tap about every 170 ms. No separate release for a hold.
- **No hook switch.** Detecting a lift would need a separate sensor (e.g. a reed switch).
- **No button reports at all until the host reads the HID report descriptor** (`GET_DESCRIPTOR` type 0x22). Windows always reads it.
- **Never send `GET_REPORT`:** the handset STALLs, and polling it hung the S3's USB host stack until the watchdog reset the chip.
- **Espressif's `usb_host_hid` (1.2.1) delivered no reports** from this handset (possibly because of the missing descriptor read; untested).

## 4. Audio quality

- **16 kHz is enough** (listening test 2026‑10‑02, [`Tools/spikes/audio-loopback`](../../../Tools/spikes/audio-loopback)). Direct 48 kHz and a round trip via 16 kHz sound the same; via 8 kHz is clearly worse. The handset's own audio stops somewhere below 8 kHz. See [ADR-003](../../Decisions/ADR-003-g722-wideband-codec.md).
- **Mic clock:** +178 ppm measured (48008 Hz).
- **Earpiece loudness:** both handsets' earpieces are far louder at 1–2 kHz than at the NZ ring's 400/450 Hz; overdriving 400/450 Hz into clipping is still not loud enough to hear a ring with the handset on a table (2026‑10‑31). The ring uses a 1000/1250 Hz warble instead ([audio-pipeline §6](../../Design/phone-client/audio-pipeline.md#6-tones)).
- **AB13X mic is quiet:** adult about −33 dBFS, child −28 to −51 dBFS in recorded calls, against telephony's ~−20 dBFS.

### 4.1 Wi‑Fi growl (AB13X)

Wi‑Fi transmit puts a rhythmic growl into the AB13X mic (measured 2026‑10‑03):

| Condition | Mic noise floor |
|---|---|
| Wi‑Fi idle or off | about −43 dBFS |
| Call‑like traffic (50 packets/s) at 20 dBm | about −27 dBFS |
| Same at 8 dBm | about −36 dBFS |
| Same at 2 dBm | no better than 8 dBm |

Strongest components are multiples of 16.7 Hz (a 60 ms repeat). Part scales with RF power and part doesn't, pointing at current spikes on the shared 5 V.

- An inline EMI filter on the handset's 5 V (2026‑10‑12) cut noise between words from −35…−39 to −51…−57 dBFS, but the AB13X **still growls through it** in bursts as loud as a child's voice.
- The **`0B23` doesn't need the filter**: raw background −78…−79 filtered, −81…−82 unfiltered.

| Handset | Raw background | Sent to the far end |
|---|---|---|
| AB13X, filtered | −64 to −65 dBFS, bursts to −33 | −25 dBFS typical at +28 dB gain (before the background ceiling) |
| `0B23`, filtered | −78 to −79 | about −74 (gated) |
| `0B23`, unfiltered | −81 to −82 | about −76 (gated) |

### 4.2 Current draw (AB13X)

Measured 2026‑12‑23 on phone 2's board supply, idle on Wi‑Fi at 14 dBm, with the `PLAY` bench command (`chalkphone_main.c`). The meter reads to the nearest 10 mA, so the handset's share is the difference of two readings, give or take 10 mA:

| State | Board total | Handset |
|---|---|---|
| No handset | 0.13–0.14 A | — |
| Handset idle, or a steady 1 kHz sine at −12 dBFS, earpiece volume 80% | 0.15–0.16 A | about 20 mA |
| Ring warble at full scale with no pauses, earpiece volume 100% (the loudest the firmware plays) | 0.16–0.17 A | about 30 mA |

- **Speech‑level audio** made no difference the meter could see; **the loudest ring** added about 10 mA.
- **For an RC filter in the handset's 5 V** (against the [Wi‑Fi growl](#41-wifi-growl-ab13x)): the resistor carries only the handset's current, so its drop is about 30 mA × R at worst, e.g. 0.14 V for 4.7 Ω, 0.3 V for 10 Ω. 10 Ω with 1000 µF puts the corner (16 Hz) below the growl's 16.7 Hz fundamental. The handset still needs about 4.4–4.75 V (USB's floor), so check the connector voltage under Wi‑Fi load first. *Not yet tried.*

## 5. Getting stuck after an ESP reset

The handset keeps its 5 V through an ESP reset (the soldered OTG jumper feeds it straight through), and can get stuck (2026‑10‑03):

| Symptom | What clears it |
|---|---|
| Mic silent, everything else fine | Restarting the mic stream, usually within 60 ms |
| Mic silent, restart doesn't help | Only removing the handset's power. A USB bus reset or root‑port power‑cycle re‑enumerates it but the mic stays silent |
| Half‑enumerated: `No endpoint descriptor found` | Root‑port power‑cycle |

Keeping both streams running while idle avoided the first symptom over an 11.5 h overnight run (2026‑10‑04).

**Hardware fix (not built yet):** a GPIO‑driven high‑side switch (P‑MOSFET or USB load‑switch IC) on the handset's VBUS, cycled at boot and as the last step of both watchdogs.

## 6. Connection

- **Plug in directly, not through a hub** (2026‑10‑02). Through a USB‑C dock with a VIA hub, every mic packet arrived empty and enumeration failed 8 of 8 boots by the end. Direct, it enumerates first time and the mic delivers 96 B per 1 ms packet.
- **Watch the EMI filter's wiring:** a loose joint showed as no enumeration and once `HUB: Root port reset failed`.
