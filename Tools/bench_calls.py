"""Bench test calls between two ChalkPhones over their serial consoles.

Needs firmware built with menuconfig -> ChalkPhone -> Spikes -> Bench commands. Each phone takes
CALL <number>, ANSWER, HANGUP and STATE on its console; this script drives two of them, checks each step
in their logs, and prints the call audio stats.

    python bench_calls.py COM19 8162 COM21 2749                 # A calls B, then B calls A
    python bench_calls.py COM19 8162 COM21 2749 --hold 60 --rounds 3

Each round: the caller dials, the callee answers, the call holds, then the callee hangs up (the caller
should log "ended by the other side": its call-ended tone).
"""
import argparse
import re
import sys
import threading
import time

import serial


class Phone:
    def __init__(self, port: str, number: str, name: str, log):
        self.number, self.name = number, name
        self.s = serial.Serial()                # DTR and RTS low before opening: no reset (they drive EN and GPIO0)
        self.s.port, self.s.baudrate, self.s.timeout = port, 115200, 0.2
        self.s.dtr = self.s.rts = False
        self.s.open()
        self.lines: list[str] = []
        self.lock = threading.Lock()
        self.log = log
        threading.Thread(target=self._read, daemon=True).start()

    def _read(self):
        buf = b""
        while True:
            buf += self.s.read(4096)
            while b"\n" in buf:
                raw, buf = buf.split(b"\n", 1)
                line = raw.decode("utf-8", errors="replace").rstrip("\r")
                with self.lock:
                    self.lines.append(line)
                if self.log:
                    self.log.write(f"[{self.name}] {line}\n")

    def mark(self) -> int:
        with self.lock:
            return len(self.lines)

    def since(self, mark: int) -> list[str]:
        with self.lock:
            return self.lines[mark:]

    def wait(self, pattern: str, mark: int, timeout: float) -> str | None:
        rx = re.compile(pattern)
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            for ln in self.since(mark):
                if rx.search(ln):
                    return ln
            time.sleep(0.1)
        return None

    def cmd(self, c: str, timeout: float = 3) -> str:
        """Send a command and return its reply line. With a longer timeout, resend every 2 s."""
        end = time.monotonic() + timeout
        while True:
            m = self.mark()
            self.s.write(c.encode() + b"\r\n")
            r = self.wait(r"^(OK|ERR)\b", m, min(2.0, max(end - time.monotonic(), 0.1)) if timeout > 3 else timeout)
            if r is not None:
                return r
            if time.monotonic() >= end:
                raise SystemExit(f"{self.name}: no reply to {c} (not running, or bench commands not built in?)")


def step(ok: bool, what: str) -> bool:
    print(f"  {'pass' if ok else 'FAIL'}  {what}")
    return ok


def rtp_summary(lines: list[str]) -> str:
    stats = [ln for ln in lines if "RTP tx" in ln]
    if not stats:
        return "no RTP stats (call shorter than 10 s?)"
    last = stats[-1]
    m = re.search(r"RTP tx (\d+), rx (\d+), late (\d+), resyncs (\d+), silence (\d+) ms", last)
    return f"tx {m[1]}, rx {m[2]}, late {m[3]}, resyncs {m[4]}, silence {m[5]} ms" if m else last


TONE_RESULTS: dict[str, list[tuple[float, float, float]]] = {}   # path -> (delay ms, level dBFS, purity dB)
TONE_MISSED: dict[str, int] = {}
BURSTS = 5


def tone_test(src: Phone, dst: Phone) -> None:
    """src sends 1 kHz bursts; src's own mic hears each from dst's earpiece (handsets head to tail)."""
    m = src.mark()
    if not src.cmd(f"TONE {BURSTS}").startswith("OK"):
        print(f"  FAIL  tone {src.name}->{dst.name}: not in a call")
        return
    path = f"{src.number}->{dst.number}"
    end = time.monotonic() + BURSTS * 0.7 + 3
    while time.monotonic() < end and sum(1 for ln in src.since(m) if "Tone burst" in ln) < BURSTS:
        time.sleep(0.2)
    got = []
    for ln in src.since(m):
        r = re.search(r"Tone burst \d+: delay (\d+) ms, level (-?[\d.]+) dBFS, purity (-?[\d.]+) dB", ln)
        if r:
            got.append(tuple(float(x) for x in r.groups()))
        elif "Tone burst" in ln:
            TONE_MISSED[path] = TONE_MISSED.get(path, 0) + 1
    TONE_RESULTS.setdefault(path, []).extend(got)
    if got:
        d = [g[0] for g in got]
        print(f"    tone {path}: {len(got)}/{BURSTS} heard, delay {min(d):.0f}-{max(d):.0f} ms, "
              f"level {sum(g[1] for g in got) / len(got):.1f} dBFS, purity {sum(g[2] for g in got) / len(got):.1f} dB")
    else:
        print(f"    tone {path}: none of {BURSTS} heard")


def call(a: Phone, b: Phone, hold: float, tone: bool = False) -> bool:
    print(f"{a.name} ({a.number}) calls {b.name} ({b.number})")
    ma, mb = a.mark(), b.mark()
    good = step(a.cmd(f"CALL {b.number}").startswith("OK"), f"{a.name} dials")
    good &= step(b.wait(r"Ringing:", mb, 15) is not None, f"{b.name} rings")
    if not good:
        a.cmd("HANGUP")
        return False
    time.sleep(1.5)
    good &= step(b.cmd("ANSWER").startswith("OK"), f"{b.name} answers")
    good &= step(a.wait(r"Call audio (started|updated)", ma, 10) is not None, f"{a.name} audio up")
    good &= step(b.wait(r"Call audio started", mb, 10) is not None, f"{b.name} audio up")
    t_end = time.monotonic() + hold
    if tone:
        time.sleep(2)                       # let the jitter buffers settle
        tone_test(a, b)
        time.sleep(1)
        tone_test(b, a)
    time.sleep(max(t_end - time.monotonic(), 0))
    mh = a.mark()
    good &= step(b.cmd("HANGUP").startswith("OK"), f"{b.name} hangs up")
    good &= step(a.wait(r"ended by the other side", mh, 10) is not None, f"{a.name} plays the call-ended tone")
    time.sleep(1)
    good &= step("IDLE" in a.cmd("STATE") and "IDLE" in b.cmd("STATE"), "both idle again")
    print(f"    {a.name} audio: {rtp_summary(a.since(ma))}")
    print(f"    {b.name} audio: {rtp_summary(b.since(mb))}")
    for p, m in ((a, ma), (b, mb)):
        ram = [ln for ln in p.since(m) if "RAM in a call" in ln]
        if ram:
            low = min(int(re.search(r"lowest since boot (\d+)", ln)[1]) for ln in ram)
            print(f"    {p.name} RAM: lowest since boot {low} bytes")
    return good


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("port_a")
    ap.add_argument("number_a")
    ap.add_argument("port_b")
    ap.add_argument("number_b")
    ap.add_argument("--hold", type=float, default=30, help="seconds each call stays up (default 30)")
    ap.add_argument("--rounds", type=int, default=1, help="each round is one call each way")
    ap.add_argument("--log", help="write both phones' full logs here")
    ap.add_argument("--tone", action="store_true",
                    help="in each call, a 1 kHz tone test each way (handsets laid head to tail): delay, level, "
                         "purity, dropouts")
    args = ap.parse_args()

    log = open(args.log, "w", encoding="utf-8", buffering=1) if args.log else None
    a = Phone(args.port_a, args.number_a, "A", log)
    b = Phone(args.port_b, args.number_b, "B", log)
    time.sleep(0.5)
    for p in (a, b):
        end = time.monotonic() + 40
        while "REGISTERED" not in (st := p.cmd("STATE", timeout=20)) and time.monotonic() < end:
            time.sleep(2)               # just flashed or restarted: wait for registration
        print(f"{p.name} ({p.number}): {st}")

    passed = 0
    total = 0
    for r in range(args.rounds):
        for x, y in ((a, b), (b, a)):
            total += 1
            passed += call(x, y, args.hold, args.tone)
            time.sleep(3)
    print(f"\n{passed}/{total} calls passed")
    for path, rs in TONE_RESULTS.items():
        n = len(rs)
        if not n:
            continue
        d = sorted(r[0] for r in rs)
        print(f"tone {path}: {n} bursts heard, {TONE_MISSED.get(path, 0)} missed; delay median {d[n // 2]:.0f} ms "
              f"(min {d[0]:.0f}, max {d[-1]:.0f}), level {sum(r[1] for r in rs) / n:.1f} dBFS, "
              f"purity {sum(r[2] for r in rs) / n:.1f} dB")
    return 0 if passed == total else 1


if __name__ == "__main__":
    sys.exit(main())
