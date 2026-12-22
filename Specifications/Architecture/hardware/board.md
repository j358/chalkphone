# Phone Board

> **Related:** [handsets.md](handsets.md), [Design: firmware overview](../../Design/phone-client/firmware-overview.md)

## 1. Board

**ESP32‑S3 N16R8** on a YD‑ESP32‑S3 style board: 16 MB flash, 8 MB octal PSRAM (checked with esptool, 2026‑10‑03). Wi‑Fi 2.4 GHz only. Native USB OTG drives the handset.

**USB power:** the native USB port gives no 5 V by default. Solder the **`USB‑OTG`** jumper closed and leave `IN‑OUT` open. This is the tested setup. Holding the jumper by hand caused constant brownout resets. A powered hub supplies 5 V too, but the one tested broke the mic ([handsets.md §6](handsets.md#6-connection)); with a hub the firmware also needs `CONFIG_USB_HOST_HUBS_SUPPORTED=y`.

## 2. Pin map

| GPIO | Use |
|---|---|
| 5, 6, 7, 15, 16, 17, 18 | **Keypad** (3×4) |
| 19, 20 | USB (handset) |
| 26–32 | Flash and PSRAM's shared bus (26 is PSRAM's chip select). Not brought out by the WROOM‑1 module |
| **35–37** | **PSRAM** (octal bus). The octal bus is GPIO 33–37 on the chip (data 4–7 on 33–36, strobe on 37, per ESP‑IDF's `soc/esp32s3/include/soc/spi_pins.h`), but the WROOM‑1 module doesn't bring out 33 and 34, so 35–37 are the ones that matter here; pinouts showing 33–37 are the chip's, ones showing them free are for quad‑PSRAM parts. Keypad layout 1 uses them as GPIO, which works only with PSRAM off (`CONFIG_SPIRAM` unset, as today) |
| 43, 44 | Console UART |
| 48 | On‑board WS2812 RGB LED (status light) |
| 0, 3, 45, 46 | Strapping pins; avoid |
| **Free:** 1, 2, 4, 8–14, 21, 38–42, 47 | Ringer, handset VBUS switch, lift sensor |

## 3. Keypad wiring

A common "phone‑style" 3×4 matrix keypad. A pin‑pair probe found the keypad's pin order is **C2 R1 C1 R4 C3 R3 R2**. Hand‑soldered boards differ, so the firmware knows several wirings and each phone picks one ([firmware-overview §2](../../Design/phone-client/firmware-overview.md#2-configuration)):

| Layout | Keypad pins 1–7 on GPIO | Columns, left to right | Rows, top to bottom | Notes |
|---|---|---|---|---|
| 0 | 5, 6, 7, 15, 16, 17, 18 | 7, 5, 16 | 6, 18, 17, 15 | The original wiring |
| 1 | 40, 39, 38, 37, 36, 35, 0 | 38, 40, 36 | 39, 0, 35, 37 | Soldered in reverse order. **GPIO 35–37 are the octal PSRAM's pins**, usable only while PSRAM stays off. GPIO 0 (BOOT strap) is a row input, safe because no column is driven at reset; the BOOT button can't be used as a phone button with this layout |
| 2 | 46, 3, 8, 18, 17, 16, 15 | 8, 46, 17 | 3, 15, 16, 18 | GPIO 46 and 3 are straps; neither is driven at reset |

At start the firmware drives each column low and reads it back, and checks each row idles high, logging any dead line.

## 4. Not yet fitted

- **Handset VBUS switch:** a GPIO‑driven high‑side switch so the firmware can power‑cycle a stuck handset ([handsets.md §5](handsets.md#5-getting-stuck-after-an-esp-reset)).
- **Ringer:** a piezo or small speaker. The earpiece is too quiet to ring across a room ([FR-PHN-014](../../Requirements/domain/phone-device.md#4-sound)).
- **Display:** maybe a 128×32 or 128×64 I²C OLED (SSD1306/SH1106).
- **Lift sensor:** maybe a reed switch, since the handsets have no hook switch.
