# USB Handset Host (DS-PHN-001)

> **Realises:** [FR-PHN-001](../../Requirements/domain/phone-device.md#1-handset), [FR-PHN-002](../../Requirements/domain/phone-device.md#1-handset), [FR-PHN-003](../../Requirements/domain/phone-device.md#1-handset), [FR-PHN-006](../../Requirements/domain/phone-device.md#2-buttons)
>
> **Hardware facts:** [Architecture/hardware/handsets.md](../../Architecture/hardware/handsets.md)

How the firmware drives a USB audio 1.0 handset from the ESP32‑S3's OTG port: two isochronous audio streams, one HID interrupt endpoint for the buttons, and watchdogs for a handset that gets stuck.

## 1. USB host

- The S3 is host on its native port, Full‑Speed. The handset is powered from the board's 5 V through the soldered `USB‑OTG` jumper.
- **Custom FIFO split** of the S3's 200‑line (800 B) USB FIFO. No ESP‑IDF preset fits both the 384 B speaker endpoint and the 208 B mic endpoint:

| FIFO | Lines | Limit | Serves |
|---|---|---|---|
| RX | 72 | IN MPS 280 B | mic 208 B, HID 16 B |
| Periodic TX | 96 | OUT 384 B | speaker 384 B |
| Non‑periodic TX | 32 | 128 B | EP0 (64 B) |

With a preset, opening the speaker fails with `EP MPS (384) exceeds supported limit`.

## 2. Audio streams

- Espressif's `usb_host_uac` component opens both streams.
- **Format choice:** search every alt setting for 16‑bit samples at 48 kHz. The `0B23` lists 24‑bit first, so this picks alt 2.
- **Mic:** mono, or stereo mixed down to mono.
- **Speaker:** stereo 16‑bit; the mono call audio goes into both channels (the AB13X plays only the left).
- **Both streams stay open while idle.** Opening only for calls let the AB13X's mic go silent after long idle periods.
- **Volume:** set on the handset's own feature units (earpiece unit 2, mic unit 5) with standard UAC control requests. Earpiece starts at 80 %, mic fixed at 80 %.

## 3. Buttons (HID)

`usb_host_hid` gets no reports from these handsets, so `buttons.c` is its own USB host client:

1. Find the HID interface and its interrupt IN endpoint in the configuration descriptor.
2. **Read the HID report descriptor** (`GET_DESCRIPTOR` 0x22). The handset sends nothing until this is done.
3. **Parse the descriptor for the buttons:** Consumer Play/Pause or Telephony Hook Switch/Flash → phone button; Consumer Volume Up/Down → + and −. Handles an optional report ID. Falls back to the AB13X layout if the descriptor can't be read or has none of them.
4. Claim the interface and keep one interrupt IN transfer queued.
5. **Act on changes in the button bits**, not on every report (held buttons repeat).
6. A transfer that fails with a USB error is retried after clearing the endpoint halt. One bus error just after plug‑in used to leave the buttons dead.
7. **Never send `GET_REPORT`.**

The phone button's press and release are timed in `buttons.c`: release before 1 s is a short press; reaching 1 s fires the long press.

## 4. Recovery

**Mic watchdog** ([FR-PHN-003](../../Requirements/domain/phone-device.md#1-handset)):

```text
no full mic frame for 2 s
  → stop and restart the mic stream            (stage 1)
still nothing for 2 s
  → power-cycle the root port for 1 s          (stage 2)
still nothing
  → log "replug the handset" every 60 s        (stage 3)
```

**Enumeration watchdog:** a device attached for 5 s without both streams open gets a root‑port power‑cycle, up to 3 tries.

**Gap:** a root‑port power‑cycle doesn't clear the worst stuck state, because the handset keeps its 5 V. FR‑PHN‑003 stays `partial` until the board has a GPIO‑switched VBUS ([board §4](../../Architecture/hardware/board.md#4-not-yet-fitted)). Then the watchdogs end with a VBUS cycle, and boot starts with one.

## 5. Tests

None automated yet. Hardware checks are done by hand on the bench. The descriptor parser was tested offline on both layouts, but not yet on a real AB13X.
