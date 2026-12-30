# Phone Device

> **Related:** [Calling](calling.md), [Security and Privacy](security-and-privacy.md)
>
> **Hardware facts:** [Architecture/hardware/handsets.md](../../Architecture/hardware/handsets.md), [Architecture/hardware/board.md](../../Architecture/hardware/board.md)

This specification defines what a kid experiences with the ChalkPhone device itself: the handset, its buttons, the keypad, the status light, the sound and how it is set up. It is the authoritative reference for the PhoneClient firmware. Who may be called is in [Calling](calling.md).

The device is deliberately minimal: no screen, no browser, no apps. A kid lifts the handset, presses a button or types a short number.

---

## 1. Handset

**[FR-PHN-001]** The phone works with a USB‑C audio handset plugged directly into it. Both tested models are supported: `001F:0B21` (AB13X) and `001F:0B23`.

**[FR-PHN-002]** The phone powers the handset from its own USB port. No hub or external supply is needed.

**[FR-PHN-003]** If the handset stops delivering microphone audio, the phone recovers it without anyone unplugging anything, within 10 s *(partial: needs a switchable handset supply; see [usb-handset design](../../Design/phone-client/usb-handset.md#4-recovery))*.

---

## 2. Buttons

The handset has three buttons: the **phone button**, **+** and **−**.

**[FR-PHN-004]** The phone button answers a ringing call, ends a call in progress, cancels an outgoing call that is still ringing, and dials the typed number when digits have been typed.

**[FR-PHN-005]** The keypad's `*` and `#` keys do exactly what a short press of the phone button does.

**[FR-PHN-006]** **+** and **−** change the earpiece volume in 5 % steps, between 0 % and 100 %. Volume starts at 80 % after power‑up.

**[FR-PHN-023]** After the phone button, `*` or `#` answers, hangs up or dials, or a long press redials, further presses of those keys are ignored for 0.75 s, so a double tap can't answer and then hang up straight away.

---

## 3. Keypad

**[FR-PHN-007]** The phone has a 3×4 keypad (`0`–`9`, `*`, `#`).

**[FR-PHN-008]** While idle, each digit pressed is added to the number being typed (up to 15 digits) and plays its DTMF tone in the earpiece.

**[FR-PHN-009]** Typed digits are forgotten 30 s after the last key press.

**[FR-PHN-010]** Digit keys are ignored while the phone is ringing or in a call.

---

## 4. Sound

**[FR-PHN-011]** An incoming call rings in the earpiece in the NZ ring cadence (0.4 s on, 0.2 s off, 0.4 s on, 2 s off). The ring starts quieter and builds up over the first few rings to as loud as the earpiece can play. Pressing **+** or **−** while it rings sets the ring to that volume until the ringing stops. When the ringing stops, the earpiece returns to the volume the kid set.

**[FR-PHN-012]** The phone sends the kid's speech at a typical level of −20 dBFS ±6 dB, with no clipping, whichever supported handset is used.

**[FR-PHN-013]** In pauses, the background noise sent to the far end is at least 10 dB below the speech level.

**[FR-PHN-014]** An incoming call is audible across a room, not only near the handset *(deferred: needs a ringer on the device)*.

---

## 5. Status light

**[FR-PHN-015]** The phone's light shows its state:

| State | Light |
|---|---|
| No Wi‑Fi | dim red |
| Wi‑Fi up, connecting to the service | amber |
| Ready (registered) | green |
| The service refused the phone's login | magenta |
| Incoming call | flashing blue |
| Calling out | flashing cyan |
| In a call | blue |

**[FR-PHN-028]** A ready phone with a missed call ([FR-CAL-026](calling.md#36-missed-calls)) shows green with a short dark gap (1.8 s on, 0.2 s off) instead of steady green. The rhythm differs from the needs‑setup blink, so it doesn't rely on colour alone. Call states still take over the light, and a phone that isn't ready shows its connection state instead.

---

## 6. Connectivity

**[FR-PHN-016]** After a Wi‑Fi or server outage, the phone reconnects and becomes ready again within 2 minutes of the network returning, with no button presses.

**[FR-PHN-017]** The phone stays ready unattended for at least 24 h on a stable network, with no reboot *(partial: 11.5 h tested on 2026‑10‑04)*.

**[FR-PHN-018]** The server address, port and SIP account can be changed without reflashing the firmware *(settings arrive through setup, [§7](#7-setup); phones not yet set up still use compiled‑in ones)*.

---

## 7. Setup

**[FR-PHN-019]** A parent sets up a new phone from the parent web app, in a desktop browser, over a USB cable, with nothing else to install ([ADR-013](../../Decisions/ADR-013-phone-setup-from-browser.md)).

**[FR-PHN-020]** Every phone runs the same firmware image. Its Wi‑Fi network, server, account and certificate are settings that survive a power cycle.

**[FR-PHN-021]** The settings format is documented, so a phone can also be set up from any serial terminal without the web app.

**[FR-PHN-022]** A phone without settings shows this on its light and waits for setup; it makes no attempt to connect.

**[FR-PHN-024]** A parent can install the firmware on a blank board from the web app, in a desktop browser, over a USB cable, with nothing else to install ([ADR-018](../../Decisions/ADR-018-firmware-from-the-browser.md)).

**[FR-PHN-025]** Installing or updating a phone's firmware keeps its settings and key: it needs no new setup and no new certificate. Erasing them is a separate, explicit step.

**[FR-PHN-026]** The setup page shows the phone's firmware version and the one its server offers, and offers an update only when the firmware itself has changed. The firmware comes only from the phone's own server.

**[FR-PHN-027]** An install or update that fails or is interrupted can be retried until it works; it never leaves the board unrecoverable.

**[FR-PHN-029]** A phone reports its firmware version to its server when it connects. A parent sees it on the phone's page, with a note when the server offers a different version, without plugging the phone in.

---

## 8. Deferred

- A display (I²C OLED with caller number and status). Names never reach the phone ([FR-MGT-019](management.md#6-names)).
- Wi‑Fi setup without a computer (soft‑AP or BLE).
- A lift (hook) sensor. The handsets have no hook switch.

## 9. Cross-References

| Topic | Specification |
|---|---|
| Handset behaviour and measurements | [Architecture/hardware/handsets.md](../../Architecture/hardware/handsets.md) |
| Firmware design | [Design/phone-client/](../../Design/phone-client/) |
| Setup over USB | [Design/phone-client/device-setup.md](../../Design/phone-client/device-setup.md) |
| What a call does | [Calling](calling.md) |
| Wi‑Fi password and device key | [Security and Privacy](security-and-privacy.md) |
