# Tools

| Path | What |
|---|---|
| [serial_capture.py](serial_capture.py) | Capture the phone's serial log to a file |
| [spikes/usb-probe](spikes/usb-probe) | ESP‑IDF probe that enumerates a USB handset and dumps its descriptors. `handset-probe.log` is the AB13X dump behind [handsets.md](../Specifications/Architecture/hardware/handsets.md) |
| [spikes/audio-loopback](spikes/audio-loopback) | Mic → 48/16/8 kHz rate conversion → earpiece, with the LED showing the mode. Ran the 2026‑10‑02 listening test ([ADR-003](../Specifications/Decisions/ADR-003-g722-wideband-codec.md)). Its button actions use `usb_host_hid`, which gets no reports from these handsets |

Spikes are kept for re‑running hardware experiments. They aren't product code, carry no `Verifies:` annotations, and aren't maintained alongside the firmware.
