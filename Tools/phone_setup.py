"""Set up a ChalkPhone over its USB serial console: the setup protocol in Source/PhoneClient/main/setup.h.

The bench and terminal route to what the web app's setup page does over Web Serial (DS-PHN-005).

    python phone_setup.py COM21 --show
    python phone_setup.py COM21 --ssid MyWiFi --host 192.168.1.10 --user 1234 --keypad 1
    python phone_setup.py COM21 --clear
    python phone_setup.py COM21 --host sip.example --user 1234 --sip-pass --tls 1 \
        --cert-api http://server:8095 --login parent@example.org

Only the given settings change; the rest keep their stored values. Passwords not given on the command
line are asked for (--wifi-pass / --sip-pass with no value), so they stay out of the shell history.

With --cert-api, the phone also gets its certificate for mutual TLS, as the setup page does: the phone makes its
key and a request (CSR), the server signs it (POST /api/phones/<number>/certificate, signed in as --login, password
from CHALKPHONE_API_PASS or asked), then SET cert with the certificate and SET ca with the ChalkPhone root.
"""
import argparse
import getpass
import json
import os
import sys
import time
import urllib.request
from http.cookiejar import CookieJar
from urllib.parse import quote

import serial

SETTINGS = [  # (option, protocol key)
    ("ssid", "wifi_ssid"),
    ("wifi_pass", "wifi_pass"),
    ("host", "sip_host"),
    ("sip_port", "sip_port"),
    ("user", "sip_user"),
    ("sip_pass", "sip_pass"),
    ("tls", "sip_tls"),
    ("tx_dbm", "wifi_tx_dbm"),
    ("keypad", "keypad"),
]
ASK = object()


class Phone:
    def __init__(self, port: str):
        # Opening the port with DTR and RTS deasserted doesn't reset the board, but some drivers pulse
        # them anyway: open() below copes either way by retrying SETUP while the phone boots.
        self.s = serial.Serial()
        self.s.port, self.s.baudrate, self.s.timeout = port, 115200, 0.2
        self.s.dtr = self.s.rts = False
        self.s.open()

    def line(self, timeout: float) -> str | None:
        end = time.monotonic() + timeout
        buf = b""
        while time.monotonic() < end:
            c = self.s.read(1)
            if c in (b"\n",):
                return buf.decode("utf-8", errors="replace").strip("\r")
            buf += c
        return None

    def send(self, cmd: str) -> None:
        self.s.write(cmd.encode() + b"\r\n")

    def open(self, seconds: float = 15) -> str:
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            self.s.reset_input_buffer()
            self.send("SETUP")
            t = time.monotonic() + 1
            while time.monotonic() < t:
                ln = self.line(1)
                if ln and ln.startswith("OK chalkphone setup v1"):
                    return ln
        raise SystemExit("No answer to SETUP: is this a ChalkPhone, and is anything else using the port?")

    def ask(self, cmd: str, timeout: float = 3) -> list[str]:
        """Send a command and collect lines up to its OK or ERR."""
        self.send(cmd)
        out = []
        while True:
            ln = self.line(timeout)
            if ln is None:
                raise SystemExit(f"No reply to {cmd.split()[0]}")
            if ln == "OK" or ln.startswith("ERR"):
                out.append(ln)
                return out
            out.append(ln)


def sign(api: str, login: str, number: str, csr: str) -> dict:
    """The server signs the phone's request: returns certificate, issuing_ca, root_ca (base64 DER), not_after."""
    password = os.environ.get("CHALKPHONE_API_PASS") or getpass.getpass(f"password for {login}: ")
    web = urllib.request.build_opener(urllib.request.HTTPCookieProcessor(CookieJar()))

    def post(path: str, body: dict) -> dict:
        req = urllib.request.Request(api.rstrip("/") + path, json.dumps(body).encode(),
                                     {"Content-Type": "application/json"})
        with web.open(req, timeout=15) as r:
            text = r.read()
        return json.loads(text) if text else {}

    post("/api/session", {"email": login, "password": password})
    return post(f"/api/phones/{quote(number)}/certificate", {"csr": csr})


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("serial_port", metavar="PORT", help="the phone's serial port, e.g. COM21 or /dev/ttyUSB0")
    ap.add_argument("--ssid")
    ap.add_argument("--wifi-pass", dest="wifi_pass", nargs="?", const=ASK, help="no value: ask")
    ap.add_argument("--host", help="SIP server address")
    ap.add_argument("--port", dest="sip_port", type=int, help="SIP server port (default 5060)")
    ap.add_argument("--user", help="SIP account (the phone's number)")
    ap.add_argument("--sip-pass", dest="sip_pass", nargs="?", const=ASK, help="no value: ask")
    ap.add_argument("--tls", type=int, choices=(0, 1), help="1: SIP over TLS (port 5061 unless --port); 0: UDP")
    ap.add_argument("--tx-dbm", dest="tx_dbm", type=int, help="Wi-Fi transmit power, 2-20")
    ap.add_argument("--keypad", type=int, help="keypad wiring layout (keypad.h)")
    ap.add_argument("--cert-api", dest="cert_api", help="the web app's address: get the phone a certificate there")
    ap.add_argument("--login", help="parent sign-in (email) for --cert-api")
    ap.add_argument("--curve", choices=("p256", "p384"), default="p256",
                    help="with --cert-api: the curve of the phone's key (another one replaces the stored key)")
    ap.add_argument("--show", action="store_true", help="print the settings (passwords as *) and stop")
    ap.add_argument("--clear", action="store_true", help="erase the settings (factory reset) and restart")
    args = ap.parse_args()
    values = {key: getattr(args, opt) for opt, key in SETTINGS}

    phone = Phone(args.serial_port)
    print(phone.open())
    restarting = False
    try:
        if args.clear:
            r = phone.ask("CLEAR")[-1]
            if r != "OK":
                raise SystemExit(f"CLEAR: {r}")
            restarting = True
            print("Settings erased; the phone is restarting.")
            return 0
        changes = {k: v for k, v in values.items() if v is not None}
        if args.show or not (changes or args.cert_api):
            print("\n".join(phone.ask("SHOW")))
            return 0
        for key, v in changes.items():
            if v is ASK:
                v = getpass.getpass(f"{key}: ")
            r = phone.ask(f"SET {key} {quote(str(v), safe='')}")[-1]
            if r != "OK":
                raise SystemExit(f"SET {key}: {r}")
        if args.cert_api:
            if not args.login:
                raise SystemExit("--cert-api needs --login")
            shown = dict((ln.split(" ", 1) + [""])[:2] for ln in phone.ask("SHOW")[:-1])
            number = shown.get("sip_user", "")
            if not number:
                raise SystemExit("set --user first: the certificate is for the phone's number")
            phone.send(f"CSR {args.curve}")
            csr = None
            end = time.monotonic() + 20      # making the key takes a moment
            while csr is None and time.monotonic() < end:
                ln = phone.line(1)
                if ln and ln.startswith("CSR "):
                    csr = ln[4:].strip()
                elif ln and ln.startswith("ERR"):
                    raise SystemExit(f"CSR: {ln}")
            if csr is None:
                raise SystemExit("No answer to CSR")
            signed = sign(args.cert_api, args.login, number, csr)
            print(f"Certificate signed for {number}, valid until "
                  f"{time.strftime('%Y-%m-%d', time.gmtime(signed['not_after']))}")
            for key, der in (("cert", signed["certificate"]), ("ca", signed["root_ca"])):
                r = phone.ask(f"SET {key} {der}")[-1]
                if r != "OK":
                    raise SystemExit(f"SET {key}: {r}")
        r = phone.ask("COMMIT")[-1]
        if r != "OK":
            raise SystemExit(f"COMMIT: {r}")
        restarting = True
        print("Saved; the phone is restarting.")
        return 0
    finally:
        if not restarting:
            phone.send("ABORT")     # close the session: the phone's log resumes
            time.sleep(0.2)


if __name__ == "__main__":
    sys.exit(main())
