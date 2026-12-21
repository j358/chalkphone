"""Capture an ESP32 serial console to stdout (and optionally a file) for a fixed time.

Non-interactive alternative to `idf.py monitor`. Resets the board via RTS on open
so boot output is captured from the start.

    python serial_capture.py COM19 --seconds 30 --out probe.log
"""
import argparse
import sys
import time

import serial


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("port")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--seconds", type=float, default=30)
    ap.add_argument("--out")
    ap.add_argument("--no-reset", action="store_true", help="don't pulse RTS to reset the board")
    args = ap.parse_args()

    out = open(args.out, "w", encoding="utf-8") if args.out else None
    with serial.Serial(args.port, args.baud, timeout=0.2) as s:
        if not args.no_reset:
            s.dtr = False       # keep GPIO0 high: normal boot, not download mode
            s.rts = True        # hold EN low
            time.sleep(0.1)
            s.rts = False
        end = time.monotonic() + args.seconds
        while time.monotonic() < end:
            data = s.read(4096)
            if data:
                text = data.decode("utf-8", errors="replace")
                sys.stdout.write(text)
                sys.stdout.flush()
                if out:
                    out.write(text)
                    out.flush()     # long runs: keep the file current if the process dies
    if out:
        out.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
