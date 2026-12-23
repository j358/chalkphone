"""A bench peer for internet mode: registers as a phone over mutual TLS, answers calls with SRTP, echoes the audio.

Lets one real phone test SRTP against an internet-mode server (DS-SEC-002) without a second phone. The server sits in
the middle and decrypts and re-encrypts each leg, so a call that echoes proves both directions of the phone's SRTP
work with Asterisk's. With the phone's TONE bench command, the bursts come back delayed by the round trip.

    set SIP_PASS=...  (the account's SIP password)    set CHALKPHONE_API_PASS=...  (the parent's sign-in)
    python Tools/srtp_echo_peer.py --host sip.example --user 1235 --api http://sip.example:8095 \\
        --login parent@example.org --seconds 300          (wait for calls; or --call 1234 to place one)

The peer makes its own P-256 key and has the server sign it, as a phone would. Needs the `cryptography` package.
"""
import argparse
import base64
import math
import hashlib
import hmac
import json
import os
import queue
import re
import secrets
import socket
import ssl
import struct
import sys
import tempfile
import threading
import time
import urllib.request
from http.cookiejar import CookieJar

from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
from cryptography.x509 import CertificateSigningRequestBuilder, Name, NameAttribute, load_der_x509_certificate
from cryptography.x509.oid import NameOID


# ---------- SRTP, AES_CM_128_HMAC_SHA1_80 (RFC 3711), written apart from the firmware's ----------

def _ctr(key: bytes, iv: bytes, data: bytes) -> bytes:
    e = Cipher(algorithms.AES(key), modes.CTR(iv)).encryptor()
    return e.update(data) + e.finalize()


class Srtp:
    def __init__(self, master: bytes):
        mk, ms = master[:16], master[16:30]

        def derive(label: int, n: int) -> bytes:
            x = bytearray(ms)
            x[7] ^= label
            return _ctr(mk, bytes(x) + b"\0\0", b"\0" * n)

        self.k, self.a, self.s = derive(0, 16), derive(1, 20), derive(2, 14)
        self.roc, self.last = 0, None

    def _iv(self, ssrc: int, index: int) -> bytes:
        x = int.from_bytes(self.s, "big") << 16
        x ^= ssrc << 64
        x ^= index << 16
        return x.to_bytes(16, "big")

    @staticmethod
    def _hdr(p: bytes) -> int:
        h = 12 + 4 * (p[0] & 0x0F)
        if p[0] & 0x10:
            h += 4 + 4 * struct.unpack("!H", p[h + 2:h + 4])[0]
        return h

    def protect(self, p: bytes) -> bytes:
        seq, ssrc = struct.unpack("!H", p[2:4])[0], struct.unpack("!I", p[8:12])[0]
        if self.last is not None and seq < self.last and self.last - seq > 0x8000:
            self.roc += 1
        self.last = seq
        h = self._hdr(p)
        out = p[:h] + _ctr(self.k, self._iv(ssrc, self.roc << 16 | seq), p[h:])
        return out + hmac.new(self.a, out + struct.pack("!I", self.roc), hashlib.sha1).digest()[:10]

    def unprotect(self, p: bytes) -> bytes | None:
        if len(p) < 22:
            return None
        body, tag = p[:-10], p[-10:]
        seq, ssrc = struct.unpack("!H", body[2:4])[0], struct.unpack("!I", body[8:12])[0]
        roc = self.roc
        if self.last is not None and seq < self.last and self.last - seq > 0x8000:
            roc += 1
        if not hmac.compare_digest(hmac.new(self.a, body + struct.pack("!I", roc), hashlib.sha1).digest()[:10], tag):
            return None
        if self.last is None or roc > self.roc or seq > self.last:
            self.roc, self.last = roc, seq
        h = self._hdr(body)
        return body[:h] + _ctr(self.k, self._iv(ssrc, roc << 16 | seq), body[h:])


# ---------- SIP over TLS ----------

class Msg:
    def __init__(self, raw: bytes):
        head, _, self.body = raw.partition(b"\r\n\r\n")
        lines = head.decode(errors="replace").split("\r\n")
        self.first = lines[0]
        self.headers = [(k.strip().lower(), v.strip()) for k, _, v in (l.partition(":") for l in lines[1:])]
        self.code = int(self.first.split()[1]) if self.first.startswith("SIP/2.0 ") else 0
        self.method = "" if self.code else self.first.split()[0]

    def get(self, name: str) -> str:
        return next((v for k, v in self.headers if k == name), "")

    def all(self, name: str) -> list[str]:
        return [v for k, v in self.headers if k == name]


class UA:
    def __init__(self, host: str, user: str, password: str, cert: str, key: str, ca: str):
        self.host, self.user, self.password = host, user, password
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
        ctx.load_verify_locations(ca)
        ctx.load_cert_chain(cert, key)
        self.sock = ctx.wrap_socket(socket.create_connection((host, 5061), timeout=5), server_hostname=host)
        self.ip, self.port = self.sock.getsockname()[:2]
        self.responses: queue.Queue[Msg] = queue.Queue()
        self.requests: queue.Queue[Msg] = queue.Queue()
        self.lock = threading.Lock()
        self.cseq, self.tag, self.call_id = 0, secrets.token_hex(4), secrets.token_hex(8)
        threading.Thread(target=self._read, daemon=True).start()

    def _read(self):
        buf = b""
        self.sock.settimeout(None)
        try:
            while True:
                while b"\r\n\r\n" not in buf:
                    chunk = self.sock.recv(65536)
                    if not chunk:
                        raise EOFError
                    buf = (buf + chunk).lstrip(b"\r\n")
                head, _, rest = buf.partition(b"\r\n\r\n")
                m = re.search(rb"(?im)^(?:content-length|l)\s*:\s*(\d+)", head)
                n = int(m.group(1)) if m else 0
                while len(rest) < n:
                    rest += self.sock.recv(65536)
                msg = Msg(head + b"\r\n\r\n" + rest[:n])
                buf = rest[n:]
                if msg.code:
                    self.responses.put(msg)
                elif msg.method == "OPTIONS":
                    self.respond(msg, 200)
                else:
                    self.requests.put(msg)
        except (OSError, EOFError, ssl.SSLError):
            print("TLS connection closed")
            os._exit(1)

    def send(self, text: str, body: bytes = b""):
        with self.lock:
            self.sock.sendall(text.encode() + body)

    def contact(self) -> str:
        return f"Contact: <sip:{self.user}@{self.ip}:{self.port};transport=tls>"

    def respond(self, req: Msg, code: int, reason: str = "OK", body: bytes = b"", to_tag: str = ""):
        to = req.get("to") + (f";tag={to_tag}" if to_tag and ";tag=" not in req.get("to") else "")
        lines = [f"SIP/2.0 {code} {reason}", *[f"Via: {v}" for v in req.all("via")], f"From: {req.get('from')}",
                 f"To: {to}", f"Call-ID: {req.get('call-id')}", f"CSeq: {req.get('cseq')}", self.contact()]
        if body:
            lines.append("Content-Type: application/sdp")
        lines.append(f"Content-Length: {len(body)}")
        self.send("\r\n".join(lines) + "\r\n\r\n", body)

    def register(self, expires: int = 300) -> int:
        ruri, to = f"sip:{self.host}", f"<sip:{self.user}@{self.host}>"
        auth = []
        for _ in range(2):
            self.cseq += 1
            self.send("\r\n".join([
                f"REGISTER {ruri} SIP/2.0", f"Via: SIP/2.0/TLS {self.ip}:{self.port};branch=z9hG4bK{secrets.token_hex(8)};rport",
                "Max-Forwards: 70", f"From: <sip:{self.user}@{self.host}>;tag={self.tag}", f"To: {to}",
                f"Call-ID: {self.call_id}", f"CSeq: {self.cseq} REGISTER", self.contact(), f"Expires: {expires}",
                "User-Agent: chalkphone-srtp-echo", *auth, "Content-Length: 0"]) + "\r\n\r\n")
            r = self.final()
            if r and r.code == 401:
                auth = [self.digest(r, "REGISTER", ruri)]
                continue
            return r.code if r else 0
        return 401

    def digest(self, chal: Msg, method: str, uri: str) -> str:
        hdr = "www-authenticate" if chal.code == 401 else "proxy-authenticate"
        p = dict(re.findall(r'(\w+)="?([^",]*)"?', chal.get(hdr)))
        md5 = lambda s: hashlib.md5(s.encode()).hexdigest()
        ha1, ha2 = md5(f"{self.user}:{p['realm']}:{self.password}"), md5(f"{method}:{uri}")
        a = f'Digest username="{self.user}", realm="{p["realm"]}", nonce="{p["nonce"]}", uri="{uri}", algorithm=MD5'
        if "qop" in p:
            cn = secrets.token_hex(8)
            a += f', response="{md5(f"{ha1}:{p["nonce"]}:00000001:{cn}:auth:{ha2}")}", qop=auth, nc=00000001, cnonce="{cn}"'
        else:
            a += f', response="{md5(f"{ha1}:{p["nonce"]}:{ha2}")}"'
        return f"{'Authorization' if chal.code == 401 else 'Proxy-Authorization'}: {a}"

    def request(self, method: str, ruri: str, to: str, call_id: str, cseq: int, extra=(), body: bytes = b"",
                branch: str = "") -> str:
        branch = branch or "z9hG4bK" + secrets.token_hex(8)
        lines = [f"{method} {ruri} SIP/2.0", f"Via: SIP/2.0/TLS {self.ip}:{self.port};branch={branch};rport",
                 "Max-Forwards: 70", f"From: <sip:{self.user}@{self.host}>;tag={self.tag}", f"To: {to}",
                 f"Call-ID: {call_id}", f"CSeq: {cseq} {method}", self.contact(), *extra]
        if body:
            lines.append("Content-Type: application/sdp")
        lines.append(f"Content-Length: {len(body)}")
        self.send("\r\n".join(lines) + "\r\n\r\n", body)
        return branch

    def call(self, target: str, body: bytes, hold: float) -> int:
        """Call target with this offer, hold the call, hang up. Returns the final status."""
        ruri, to, call_id = f"sip:{target}@{self.host}", f"<sip:{target}@{self.host}>", secrets.token_hex(8)
        extra: list[str] = []
        for _ in range(2):
            self.cseq += 1
            cseq = self.cseq
            branch = self.request("INVITE", ruri, to, call_id, cseq, extra, body)
            r = self.final(30)
            if r is None:
                return 0
            if r.code >= 300:
                self.request("ACK", ruri, r.get("to"), call_id, cseq, branch=branch)
            if r.code in (401, 407):
                extra = [self.digest(r, "INVITE", ruri)]
                continue
            break
        print(f"INVITE {target}: {r.code} {r.first.split(' ', 2)[2]}", flush=True)
        if r.code >= 300:
            return r.code
        contact = re.search(r"<([^>]+)>", r.get("contact")).group(1)
        self.request("ACK", contact, r.get("to"), call_id, cseq)
        t = r.body.decode(errors="replace")
        print("  answer: " + " | ".join(l for l in t.split("\r\n") if l.startswith(("m=", "a=crypto"))), flush=True)
        call = EchoCall(self.ip, r.body, answer=False, offer_key=self._offer_key)
        time.sleep(hold)
        call.stop()
        self.cseq += 1
        self.request("BYE", contact, r.get("to"), call_id, self.cseq)
        self.final()
        print(f"  ended: SRTP in {call.ok} good, {call.bad} refused; out {call.sent}", flush=True)
        return r.code

    def final(self, timeout: float = 10) -> Msg | None:
        end = time.time() + timeout
        while time.time() < end:
            try:
                m = self.responses.get(timeout=max(end - time.time(), 0.01))
            except queue.Empty:
                return None
            if m.code >= 200:
                return m
        return None


# ---------- The echo call ----------

class EchoCall:
    def __init__(self, ip: str, offer: bytes, answer: bool = True, offer_key: tuple | None = None):
        """offer is the far end's SDP: their offer, or with answer=False their answer to ours (offer_key)."""
        t = offer.decode(errors="replace")
        self.remote = (re.search(r"c=IN IP4 ([\d.]+)", t).group(1), int(re.search(r"m=audio (\d+)", t).group(1)))
        pts = re.search(r"m=audio \d+ RTP/SAVP ([\d ]+)", t)
        crypto = re.search(r"a=crypto:(\d+) AES_CM_128_HMAC_SHA1_80 inline:([A-Za-z0-9+/=]+)", t)
        if not pts or not crypto:
            raise ValueError("the offer has no SRTP")
        offered = pts.group(1).split()
        # PCMU when offered: the peer can read it, so it can hear the phone's tone bursts (G.722 it only echoes).
        self.pt = 0 if "0" in offered else next(int(p) for p in offered if p in ("9", "8"))
        self.tone = ToneWatch() if self.pt == 0 else None
        self.rx = Srtp(base64.b64decode(crypto.group(2)))
        if offer_key:
            key, self.sock = offer_key
        else:
            key = secrets.token_bytes(30)
            self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            self.sock.bind((ip, 0))
        self.tx = Srtp(key)
        self.sock.settimeout(0.02)
        port = self.sock.getsockname()[1]
        v = secrets.randbelow(10 ** 9)
        self.answer = ("\r\n".join([
            "v=0", f"o=- {v} {v} IN IP4 {ip}", "s=-", f"c=IN IP4 {ip}", "t=0 0", f"m=audio {port} RTP/SAVP {self.pt}",
            f"a=rtpmap:{self.pt} {'G722' if self.pt == 9 else 'PCMU' if self.pt == 0 else 'PCMA'}/8000",
            f"a=crypto:{crypto.group(1)} AES_CM_128_HMAC_SHA1_80 inline:{base64.b64encode(key).decode()}",
            "a=ptime:20", "a=sendrecv"]) + "\r\n").encode()
        self.ok = self.bad = self.sent = 0
        self.running = True
        threading.Thread(target=self._media, daemon=True).start()

    def _media(self):
        ssrc, seq, ts = secrets.randbits(32), secrets.randbits(16), secrets.randbits(32)
        pending: list[bytes] = []
        nxt = time.monotonic()
        while self.running:
            try:
                data, _ = self.sock.recvfrom(2048)
            except ConnectionResetError:     # Windows: an ICMP unreachable after the far end closed
                continue
            except socket.timeout:
                data = None
            if data:
                rtp = self.rx.unprotect(data)
                if rtp is None:
                    self.bad += 1
                else:
                    self.ok += 1
                    payload = rtp[12 + 4 * (rtp[0] & 0x0F):]
                    if self.tone:
                        self.tone.feed(payload)
                    pending.append(payload)
            if time.monotonic() >= nxt:     # every 20 ms: echo what came, else silence (keeps the path open)
                nxt += 0.02
                payload = pending.pop(0) if pending else (b"\xff" if self.pt == 0 else b"\x00") * 160
                del pending[:-5]            # don't let the echo fall behind
                hdr = struct.pack("!BBHII", 0x80, self.pt, seq, ts, ssrc)
                self.sock.sendto(self.tx.protect(hdr + payload), self.remote)
                seq, ts, self.sent = (seq + 1) & 0xFFFF, (ts + 160) & 0xFFFFFFFF, self.sent + 1

    def stop(self):
        self.running = False


def ulaw(b: int) -> int:
    b = ~b & 0xFF
    t = ((b & 0x0F) << 3) + 0x84
    t <<= (b & 0x70) >> 4
    return (0x84 - t) if b & 0x80 else (t - 0x84)


class ToneWatch:
    """Counts the phone's 1 kHz bursts (its TONE bench command) in the decrypted audio: 20 ms blocks."""

    def __init__(self):
        self.bursts, self.on, self.blocks = 0, False, 0

    def feed(self, payload: bytes):
        x = [ulaw(b) for b in payload]
        if not x:
            return
        w = 2 * math.cos(2 * math.pi * 1000 / 8000)
        s1 = s2 = 0.0
        for v in x:
            s1, s2 = v + w * s1 - s2, s1
        tone = (s1 * s1 + s2 * s2 - w * s1 * s2) / (len(x) / 2) ** 2      # amplitude squared at 1 kHz
        total = sum(v * v for v in x) / len(x) * 2
        hit = total > 1e5 and tone > 0.5 * total
        if hit and not self.on:
            self.bursts += 1
            print(f"  1 kHz burst {self.bursts} heard in the decrypted audio ({10 * math.log10(total / 2 / 32768 ** 2):.1f} dBFS)",
                  flush=True)
        self.on = hit


def certificate(api: str, login: str, number: str, work: str) -> tuple[str, str, str]:
    """A key made here, signed by the server as a phone's would be. Returns (cert, key, root) PEM paths."""
    key = ec.generate_private_key(ec.SECP256R1())
    csr = CertificateSigningRequestBuilder().subject_name(Name([NameAttribute(NameOID.COMMON_NAME, "echo-peer")])) \
        .sign(key, hashes.SHA256())
    web = urllib.request.build_opener(urllib.request.HTTPCookieProcessor(CookieJar()))

    def post(path: str, body: dict) -> dict:
        req = urllib.request.Request(api.rstrip("/") + path, json.dumps(body).encode(), {"Content-Type": "application/json"})
        with web.open(req, timeout=15) as r:
            t = r.read()
        return json.loads(t) if t else {}

    post("/api/session", {"email": login, "password": os.environ["CHALKPHONE_API_PASS"]})
    signed = post(f"/api/phones/{number}/certificate",
                  {"csr": base64.b64encode(csr.public_bytes(serialization.Encoding.DER)).decode()})
    paths = [os.path.join(work, n) for n in ("cert.pem", "key.pem", "root.pem")]
    pem = lambda der: load_der_x509_certificate(base64.b64decode(der)).public_bytes(serialization.Encoding.PEM)
    with open(paths[0], "wb") as f:
        f.write(pem(signed["certificate"]))
    with open(paths[1], "wb") as f:
        f.write(key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                                  serialization.NoEncryption()))
    with open(paths[2], "wb") as f:
        f.write(pem(signed["root_ca"]))
    return paths[0], paths[1], paths[2]


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--host", required=True)
    ap.add_argument("--user", required=True)
    ap.add_argument("--api", required=True)
    ap.add_argument("--login", required=True)
    ap.add_argument("--seconds", type=int, default=300)
    ap.add_argument("--call", help="call this number once registered (else wait for calls)")
    ap.add_argument("--clear", action="store_true", help="with --call: offer clear RTP, which should be refused")
    ap.add_argument("--hold", type=float, default=10, help="with --call: seconds before hanging up")
    args = ap.parse_args()

    with tempfile.TemporaryDirectory() as work:
        cert, key, root = certificate(args.api, args.login, args.user, work)
        ua = UA(args.host, args.user, os.environ["SIP_PASS"], cert, key, root)
    code = ua.register()
    print(f"REGISTER {args.user}: {code}", flush=True)
    if code != 200:
        return 1
    if args.call:
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        sock.bind((ua.ip, 0))
        key = secrets.token_bytes(30)
        ua._offer_key = (key, sock)
        port, v = sock.getsockname()[1], secrets.randbelow(10 ** 9)
        lines = ["v=0", f"o=- {v} {v} IN IP4 {ua.ip}", "s=-", f"c=IN IP4 {ua.ip}", "t=0 0",
                 f"m=audio {port} {'RTP/AVP' if args.clear else 'RTP/SAVP'} 0 9", "a=rtpmap:0 PCMU/8000",
                 "a=rtpmap:9 G722/8000", "a=ptime:20", "a=sendrecv"]
        if not args.clear:
            lines.insert(-2, f"a=crypto:1 AES_CM_128_HMAC_SHA1_80 inline:{base64.b64encode(key).decode()}")
        code = ua.call(args.call, ("\r\n".join(lines) + "\r\n").encode(), args.hold)
        return 0 if code < 300 else 1
    end, reg_at, call = time.time() + args.seconds, time.time(), None
    while time.time() < end:
        if time.time() - reg_at > 240:
            ua.register()
            reg_at = time.time()
        try:
            m = ua.requests.get(timeout=0.5)
        except queue.Empty:
            continue
        if m.method == "INVITE":
            try:
                new = EchoCall(ua.ip, m.body)
            except ValueError as e:
                print(f"INVITE refused: {e}", flush=True)
                ua.respond(m, 488, "Not Acceptable Here", to_tag=secrets.token_hex(4))
                continue
            if call:
                call.stop()
            call = new
            ua.respond(m, 200, body=call.answer, to_tag=secrets.token_hex(4))
            print(f"Answered with SRTP, echoing (payload type {call.pt}) to {call.remote[0]}:{call.remote[1]}", flush=True)
        elif m.method in ("BYE", "CANCEL"):
            ua.respond(m, 200)
            if call:
                call.stop()
                print(f"Call ended: SRTP in {call.ok} good, {call.bad} refused; out {call.sent}"
                      + (f"; 1 kHz bursts heard: {call.tone.bursts}" if call.tone else ""), flush=True)
                call = None
        elif m.method != "ACK":
            ua.respond(m, 200)
    return 0


if __name__ == "__main__":
    sys.exit(main())
