# Call Controls (DS-PHN-004)

> **Realises:** [FR-CAL-009](../../Requirements/domain/calling.md#33-hotline), [FR-CAL-010](../../Requirements/domain/calling.md#34-redial), [FR-CAL-011](../../Requirements/domain/calling.md#34-redial), [FR-CAL-012](../../Requirements/domain/calling.md#34-redial), [FR-CAL-014](../../Requirements/domain/calling.md#35-call-progress), [FR-CAL-023, FR-CAL-024](../../Requirements/domain/calling.md#5-established-calls), [FR-PHN-004](../../Requirements/domain/phone-device.md#2-buttons) to [FR-PHN-010](../../Requirements/domain/phone-device.md#3-keypad), [FR-PHN-015](../../Requirements/domain/phone-device.md#5-status-light), [FR-CAL-026, FR-CAL-027](../../Requirements/domain/calling.md#36-missed-calls), [FR-PHN-028](../../Requirements/domain/phone-device.md#5-status-light)
>
> **Decision basis:** [ADR-008 Server maps dialled digits](../../Decisions/ADR-008-server-maps-dialled-digits.md)

What the phone button, the keypad and the status light do, in `chalkphone_main.c` and `keypad.c`. All UI events run under one mutex, so a key, a button and a call‑state change never interleave.

## 1. The one action

The phone button's short press, `*` and `#` share one action:

| Call state | Digits typed? | Action |
|---|---|---|
| `RINGING` | — | answer |
| `CALLING`, `RINGBACK`, `ACTIVE` | — | hang up (CANCEL or BYE) |
| `IDLE` | yes | dial the typed digits as typed |
| `IDLE` | no | nothing today; **hotline** to come ([FR-CAL-009](../../Requirements/domain/calling.md#33-hotline)) |

Typed digits are cleared after the action. `*` and `#` play their key tone when idle.

**Guard:** after an answer, hang‑up or dial (and after a long‑press redial), the action ignores further presses for 0.75 s, so a double tap or a bounce can't answer and then hang up, or hang up and redial ([FR-PHN-023](../../Requirements/domain/phone-device.md#2-buttons)). A press that does nothing (idle, nothing typed) doesn't start the guard.

## 2. Long press: redial

Holding the phone button, or the keypad's `*`, 1 s calls back the last party ([FR-CAL-010](../../Requirements/domain/calling.md#34-redial)), but only when:
- the press **started** while idle (holding to hang up must not redial), and
- the call state is still idle, and
- the short‑press part of the same press didn't just dial typed digits.

No previous party → busy tone ([FR-CAL-012](../../Requirements/domain/calling.md#34-redial)).

**Redial target:** the other party's extension, saved on every incoming or outgoing call, in NVS (`kidphone`/`redial`) so it survives a reboot ([FR-CAL-011](../../Requirements/domain/calling.md#34-redial)).

**Missed call** *(built and tested on a phone, 2026‑12‑30; [FR-CAL-026, FR-CAL-027](../../Requirements/domain/calling.md#36-missed-calls))*:
- **The flag** follows the server. It's set or cleared by the `<number>-missed` message‑waiting notification ([sip-user-agent §5](sip-user-agent.md#5-notifications-from-the-server)). It isn't kept in NVS: the server resends it when the phone registers.
- **Set locally too:** an incoming call cancelled while ringing also sets it at once, so the light doesn't wait for the server. A CANCEL with `Reason: SIP;cause=200` (answered elsewhere) doesn't set it.
- **While the flag is set,** the long press dials `missed` instead of the redial target. The server maps that to the most recent missed caller, the same way it maps `hotline`. If the server has nothing, that's the busy tone.
- **Why `missed` and not redial:** a call that rang on the phone already becomes its redial target, so for that case redial alone would do. `missed` adds what the phone never saw: calls while it was offline or in another call. One rule covers both.
- **Clearing:**
  - **The server** clears the missed call as soon as `missed` is dialled, answered or not, or after an answered call with that caller in either direction. Its notification then says `no`.
  - **The phone** also clears the flag itself when it dials `missed` or has any answered call, so a locally set flag never outlasts the server's.
- **The redial target becomes the caller's real number**, never `missed`:
  - When the dialled string is `missed`, it isn't saved as the redial target when the call starts, as other dialled strings are.
  - Instead the phone saves the number in `P-Asserted-Identity` on the `200`, or on the `18x` if there's no `200` ([sip-user-agent §3](sip-user-agent.md#3-calls)).
  - With no `P-Asserted-Identity`, the old redial target stays.
  - So after the light clears, redial still reaches the same person.

## 3. Keypad

- 3×4 matrix ([board §3](../../Architecture/hardware/board.md#3-keypad-wiring)). Each column is driven low in turn (open‑drain) and the pulled‑up rows are read every 10 ms. A key counts after two equal scans.
- Idle: a digit is appended (up to 15) and plays its DTMF tone. Typed digits are forgotten 30 s after the last key; kids type slowly.
- Ringing or in a call: digits are ignored. No DTMF sending yet.

## 4. Volume

`+`/`−` step the earpiece volume 5 % between 0 and 100 %, starting at 80 %, through the handset's feature unit ([usb-handset §2](usb-handset.md#2-audio-streams)). The handset's own auto‑repeat makes holding a button sweep the volume.

While a call rings, the earpiece is at 100 % for the ring ([audio-pipeline §6](audio-pipeline.md#6-tones)). Pressing `+` or `−` then steps the kid's volume as usual and applies it to the ring too, until the ringing stops ([FR-PHN-011](../../Requirements/domain/phone-device.md#4-sound)).

## 5. Status light

The WS2812 on GPIO 48. Call states take priority over registration states:

| Priority | State | Colour |
|---|---|---|
| 1 | `RINGING` | flashing blue |
| 1 | `CALLING`, `RINGBACK` | flashing cyan |
| 1 | `ACTIVE` | blue |
| 2 | SIP `FAILED` | magenta |
| 2 | SIP `REGISTERED`, missed call | green with a short dark gap: 1.8 s on, 0.2 s off ([FR-PHN-028](../../Requirements/domain/phone-device.md#5-status-light)). It shows only where the light would otherwise be steady green: call states and every connection state take priority. Its rhythm differs from the even white needs‑setup blink, so it doesn't rely on colour alone |
| 2 | SIP `REGISTERED` | green |
| 2 | Wi‑Fi up, `REGISTERING` | amber |
| 2 | no Wi‑Fi | dim red |

## 6. Call outcome

When an outgoing call ends without being answered with a SIP failure status, the UI plays the busy tone ([FR-CAL-014](../../Requirements/domain/calling.md#35-call-progress)), **unless** the server already sent early media (a 183 with SDP) for that call. The dialplan plays its congestion, busy or emergency tone that way and then ends the call with 503, 486 or 404, so a second tone from the phone would only repeat it. Outgoing ringing plays NZ ringback ([audio-pipeline §6](audio-pipeline.md#6-tones)).

When an **active** call ends and the kid didn't hang it up (a BYE from the other side, the network lost, or a dead call), the UI plays the call‑ended pips ([FR-CAL-023](../../Requirements/domain/calling.md#5-established-calls)). A hang‑up from the phone button, `*` or `#` sets a flag that skips the tone, since the kid already knows.

**Dead call** ([FR-CAL-024](../../Requirements/domain/calling.md#5-established-calls)): during an active call a 1 s timer reads how long since the far end's last RTP packet (any payload type, comfort noise included; the clock starts with the call's audio). At 30 s the phone hangs up with a BYE, which also frees the server's leg, and plays the pips. A far end that stops sending for 30 s on purpose, such as a softphone putting the call on hold, is cut off too; ChalkPhone has no hold.

## 7. Tests

None automated. The UI logic in `chalkphone_main.c` is a candidate for extraction into a pure state machine (inputs: button, key, call state, time; outputs: SIP commands, tones, LED) so it can be unit‑tested on the host.
