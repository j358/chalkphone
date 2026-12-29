#!/usr/bin/env python3
"""End-to-end test of a server in SIP_MODE=internet (tls-and-srtp.md §7), run by run.sh inside the test stack's
network namespace. Python's standard library and the openssl command only.

Seeds a household through the web API, gets two phones' certificates signed by the server, then checks with a
small SIP-over-TLS client: no 5060, no handshake without a ChalkPhone certificate, registration, SRTP required on
both legs, and turning an account off.
"""
import base64
import http.server
import hashlib
import http.cookiejar
import json
import os
import queue
import re
import secrets
import socket
import ssl
import subprocess
import sys
import threading
import time
import urllib.error
import urllib.request

WEB = "http://127.0.0.1:8095"
SIP_HOST, SIP_PORT = "localhost", 5061
WORK = os.environ.get("E2E_WORK", "/w")
ROOT = f"{WORK}/root.crt"  # the ChalkPhone root; the server's certificate must chain to it and name localhost
PW = "e2e parent password"

results: list[bool] = []


class Alerts(http.server.BaseHTTPRequestHandler):
    """Takes the registration alerts the web service posts (ALERT_URL in run.sh)."""
    got: "queue.Queue[str]" = queue.Queue()

    def do_POST(self):
        n = int(self.headers.get("Content-Length") or 0)
        Alerts.got.put(self.rfile.read(n).decode(errors="replace"))
        self.send_response(204)
        self.end_headers()

    def log_message(self, *args):
        pass


def wait_alert(text: str, timeout: float) -> str | None:
    until = time.time() + timeout
    while time.time() < until:
        try:
            msg = Alerts.got.get(timeout=max(0.1, until - time.time()))
        except queue.Empty:
            return None
        if text in msg:
            return msg
    return None


def check(name: str, ok: bool, detail: str = "") -> bool:
    results.append(ok)
    print(f"{'PASS' if ok else 'FAIL'}  {name}" + (f"  ({detail})" if detail else ""), flush=True)
    return ok


# ---- web API ----------------------------------------------------------------------------------------------------


class Api:
    def __init__(self):
        jar = http.cookiejar.CookieJar()
        self.op = urllib.request.build_opener(urllib.request.HTTPCookieProcessor(jar))

    def call(self, method: str, path: str, body=None):
        data = json.dumps(body).encode() if body is not None else None
        headers = {"content-type": "application/json"} if data is not None else {}
        req = urllib.request.Request(WEB + path, data=data, method=method, headers=headers)
        try:
            with self.op.open(req, timeout=15) as r:
                text = r.read()
                if text and r.headers.get_content_type() == "application/json":
                    return r.status, json.loads(text)
                return r.status, text.decode(errors="replace") or None
        except urllib.error.HTTPError as e:
            return e.code, e.read().decode(errors="replace")

    def ok(self, method: str, path: str, body=None):
        status, j = self.call(method, path, body)
        if status >= 300:
            raise RuntimeError(f"{method} {path}: {status} {j}")
        return j


def openssl(*args: str, data: bytes | None = None) -> bytes:
    return subprocess.run(["openssl", *args], input=data, check=True, capture_output=True).stdout


def phone_certificate(api: Api, number: str) -> tuple[str, str]:
    """As the setup page does: a key made 'on the phone', its request signed by the server."""
    key = f"{WORK}/phone-{number}.key"
    # P-384, or P-256 with PKI_CURVE=P-256. The request is signed with openssl's default SHA-256 either way: the
    # server must keep the key's own curve whatever hash signed the request.
    curve = os.environ.get("E2E_CURVE", "P-384")
    openssl("genpkey", "-algorithm", "EC", "-pkeyopt", f"ec_paramgen_curve:{curve}", "-out", key)
    csr = openssl("req", "-new", "-key", key, "-subj", "/CN=asks-for-anything", "-outform", "DER")
    signed = api.ok("POST", f"/api/phones/{number}/certificate", {"csr": base64.b64encode(csr).decode()})
    cert = f"{WORK}/phone-{number}.crt"
    with open(cert, "wb") as f:
        f.write(openssl("x509", "-inform", "DER", "-outform", "PEM", data=base64.b64decode(signed["certificate"])))
    subject = openssl("x509", "-in", cert, "-noout", "-subject").decode().strip()
    with open(ROOT, "rb") as f:
        root_der = openssl("x509", "-outform", "DER", data=f.read())
    # The subject's spacing differs between OpenSSL versions ("CN = x" or "CN=x").
    check(f"{number}: certificate signed as chalkphone-{number}",
          re.search(rf"\bCN\s*=\s*chalkphone-{number}$", subject) is not None, subject)
    text = subprocess.run(["openssl", "x509", "-in", cert, "-noout", "-text"], capture_output=True).stdout.decode()
    check(f"{number}: certificate keeps the phone's {curve} key", f"NIST CURVE: {curve}" in text,
          re.findall(r"NIST CURVE: \S+|Unable to load.*", text))
    check(f"{number}: setup gets the ChalkPhone root to check the server",
          base64.b64decode(signed["root_ca"]) == root_der)
    return cert, key


# ---- a minimal SIP-over-TLS user agent --------------------------------------------------------------------------


def md5(s: str) -> str:
    return hashlib.md5(s.encode()).hexdigest()


class Msg:
    def __init__(self, raw: bytes):
        head, _, self.body = raw.partition(b"\r\n\r\n")
        lines = head.decode().split("\r\n")
        self.first = lines[0]
        self.headers: list[tuple[str, str]] = []
        for l in lines[1:]:
            k, _, v = l.partition(":")
            self.headers.append((k.strip().lower(), v.strip()))
        self.is_response = self.first.startswith("SIP/2.0 ")
        self.code = int(self.first.split()[1]) if self.is_response else 0
        self.method = "" if self.is_response else self.first.split()[0]

    def get(self, name: str) -> str:
        return next((v for k, v in self.headers if k == name), "")

    def all(self, name: str) -> list[str]:
        return [v for k, v in self.headers if k == name]


def sdp(crypto: bool) -> bytes:
    port = 40000 + secrets.randbelow(1000) * 2
    v = secrets.randbelow(10**9)
    lines = ["v=0", f"o=- {v} {v} IN IP4 127.0.0.1", "s=-", "c=IN IP4 127.0.0.1", "t=0 0",
             f"m=audio {port} {'RTP/SAVP' if crypto else 'RTP/AVP'} 9 0",
             "a=rtpmap:9 G722/8000", "a=rtpmap:0 PCMU/8000", "a=sendrecv"]
    if crypto:
        key = base64.b64encode(secrets.token_bytes(30)).decode()
        lines.append(f"a=crypto:1 AES_CM_128_HMAC_SHA1_80 inline:{key}")
    return ("\r\n".join(lines) + "\r\n").encode()


def srtp_sdp(body: bytes) -> bool:
    t = body.decode(errors="replace")
    return "RTP/SAVP" in t and "a=crypto:" in t


class UA:
    def __init__(self, user: str, password: str, cert: str | None, key: str | None, ca: str = ROOT):
        self.user, self.password = user, password
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
        ctx.load_verify_locations(ca)  # checks the server's certificate and name, as the phone will
        if cert:
            ctx.load_cert_chain(cert, key)
        self.sock = ctx.wrap_socket(socket.create_connection((SIP_HOST, SIP_PORT), timeout=5), server_hostname=SIP_HOST)
        self.local = "%s:%d" % self.sock.getsockname()[:2]
        self.responses: queue.Queue[Msg] = queue.Queue()
        self.requests: queue.Queue[Msg] = queue.Queue()
        self.closed = threading.Event()
        self.lock = threading.Lock()
        self.cseq = 0
        self.tag = secrets.token_hex(4)
        self.call_id = secrets.token_hex(8)
        threading.Thread(target=self._read, daemon=True).start()

    def close(self):
        try:
            self.sock.close()
        except OSError:
            pass

    def _read(self):
        buf = b""
        self.sock.settimeout(None)
        try:
            while True:
                while b"\r\n\r\n" not in buf:
                    chunk = self.sock.recv(65536)
                    if not chunk:
                        raise EOFError
                    buf += chunk
                    buf = buf.lstrip(b"\r\n")  # keepalive CRLFs
                head, _, rest = buf.partition(b"\r\n\r\n")
                n = int(re.search(rb"(?im)^(?:content-length|l)\s*:\s*(\d+)", head).group(1)) if re.search(
                    rb"(?im)^(?:content-length|l)\s*:", head) else 0
                while len(rest) < n:
                    chunk = self.sock.recv(65536)
                    if not chunk:
                        raise EOFError
                    rest += chunk
                m = Msg(head + b"\r\n\r\n" + rest[:n])
                buf = rest[n:]
                if m.is_response:
                    self.responses.put(m)
                elif m.method == "OPTIONS":  # Asterisk's qualify
                    self.respond(m, 200)
                else:
                    self.requests.put(m)
        except (OSError, EOFError, ssl.SSLError, ValueError):
            self.closed.set()

    def send(self, text: str, body: bytes = b""):
        with self.lock:
            self.sock.sendall(text.encode() + body)

    def respond(self, req: Msg, code: int, reason: str = "OK", body: bytes = b"", to_tag: str = ""):
        to = req.get("to") + (f";tag={to_tag}" if to_tag and ";tag=" not in req.get("to") else "")
        lines = [f"SIP/2.0 {code} {reason}"] + [f"Via: {v}" for v in req.all("via")] + [
            f"From: {req.get('from')}", f"To: {to}", f"Call-ID: {req.get('call-id')}", f"CSeq: {req.get('cseq')}",
            f"Contact: <sip:{self.user}@{self.local};transport=tls>"]
        if body:
            lines.append("Content-Type: application/sdp")
        lines.append(f"Content-Length: {len(body)}")
        self.send("\r\n".join(lines) + "\r\n\r\n", body)

    def request(self, method: str, ruri: str, to: str, call_id: str, cseq: int, extra: list[str] = (),
                body: bytes = b"", branch: str | None = None) -> str:
        branch = branch or "z9hG4bK" + secrets.token_hex(8)
        lines = [f"{method} {ruri} SIP/2.0", f"Via: SIP/2.0/TLS {self.local};branch={branch};rport",
                 "Max-Forwards: 70", f"From: <sip:{self.user}@{SIP_HOST}>;tag={self.tag}", f"To: {to}",
                 f"Call-ID: {call_id}", f"CSeq: {cseq} {method}", f"Contact: <sip:{self.user}@{self.local};transport=tls>",
                 "User-Agent: chalkphone-e2e", *extra]
        if body:
            lines.append("Content-Type: application/sdp")
        lines.append(f"Content-Length: {len(body)}")
        self.send("\r\n".join(lines) + "\r\n\r\n", body)
        return branch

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

    def authorization(self, chal: Msg, method: str, uri: str) -> str:
        header = "www-authenticate" if chal.code == 401 else "proxy-authenticate"
        offers = chal.all(header)
        c = next((o for o in offers if "MD5" in o.upper() or "algorithm" not in o.lower()), offers[0])
        p = dict(re.findall(r'(\w+)="?([^",]*)"?', c))
        ha1 = md5(f"{self.user}:{p['realm']}:{self.password}")
        ha2 = md5(f"{method}:{uri}")
        a = f'Digest username="{self.user}", realm="{p["realm"]}", nonce="{p["nonce"]}", uri="{uri}", algorithm=MD5'
        if "qop" in p:
            nc, cn = "00000001", secrets.token_hex(8)
            a += f', response="{md5(f"{ha1}:{p["nonce"]}:{nc}:{cn}:auth:{ha2}")}", qop=auth, nc={nc}, cnonce="{cn}"'
        else:
            a += f', response="{md5(f"{ha1}:{p["nonce"]}:{ha2}")}"'
        if "opaque" in p:
            a += f', opaque="{p["opaque"]}"'
        return f"{'Authorization' if chal.code == 401 else 'Proxy-Authorization'}: {a}"

    def register(self, expires: int = 300) -> int:
        ruri, to = f"sip:{SIP_HOST}", f"<sip:{self.user}@{SIP_HOST}>"
        extra = [f"Expires: {expires}"]
        self.cseq += 1
        self.request("REGISTER", ruri, to, self.call_id, self.cseq, extra)
        r = self.final()
        if r and r.code in (401, 407):
            self.cseq += 1
            self.request("REGISTER", ruri, to, self.call_id, self.cseq, extra + [self.authorization(r, "REGISTER", ruri)])
            r = self.final()
        return r.code if r else 0

    def invite(self, target: str, body: bytes, timeout: float = 15):
        """Returns (final response or None, call state for bye())."""
        ruri, to, call_id = f"sip:{target}@{SIP_HOST}", f"<sip:{target}@{SIP_HOST}>", secrets.token_hex(8)
        extra: list[str] = []
        for _ in range(2):
            self.cseq += 1
            cseq = self.cseq
            branch = self.request("INVITE", ruri, to, call_id, cseq, extra, body)
            r = self.final(timeout)
            if r is None:
                return None, None
            if r.code >= 300:  # ACK a failure in the same transaction
                self.request("ACK", ruri, r.get("to"), call_id, cseq, branch=branch)
            if r.code in (401, 407):
                extra = [self.authorization(r, "INVITE", ruri)]
                continue
            break
        state = None
        if 200 <= r.code < 300:
            contact = re.search(r"<([^>]+)>", r.get("contact")).group(1)
            self.request("ACK", contact, r.get("to"), call_id, cseq)
            state = (contact, r.get("to"), call_id)
        return r, state

    def bye(self, state):
        contact, to, call_id = state
        self.cseq += 1
        self.request("BYE", contact, to, call_id, self.cseq)
        return self.final()

    def next_request(self, method: str, timeout: float) -> Msg | None:
        end = time.time() + timeout
        while time.time() < end:
            try:
                m = self.requests.get(timeout=max(end - time.time(), 0.01))
            except queue.Empty:
                return None
            if m.method == method:
                return m
            if m.method not in ("ACK",):
                self.respond(m, 200)
        return None


def answer_calls(ua: UA, seen: list, notifies: list | None = None):
    """The callee: answers each INVITE with SRTP, and BYE with 200. NOTIFYs are kept in `notifies`."""
    def run():
        while not ua.closed.is_set():
            try:
                m = ua.requests.get(timeout=0.5)
            except queue.Empty:
                continue
            if m.method == "INVITE":
                seen.append(m)
                ua.respond(m, 200, body=sdp(crypto=True), to_tag=secrets.token_hex(4))
            elif m.method in ("BYE", "CANCEL", "NOTIFY", "INFO"):
                if m.method == "NOTIFY" and notifies is not None:
                    notifies.append(m)
                ua.respond(m, 200)
    threading.Thread(target=run, daemon=True).start()


def refused_without(cert: str | None, key: str | None, user: str, password: str) -> tuple[bool, str]:
    """True when a client with this certificate gets no SIP answer at all."""
    try:
        ua = UA(user, password, cert, key)
    except (ssl.SSLError, OSError) as e:
        return True, f"handshake failed: {type(e).__name__}"
    code = ua.register()
    ua.close()
    return code == 0, f"REGISTER got {code or 'nothing'}"


def wait_mwi(notifies: list, number: str, waiting: str, timeout: float) -> Msg | None:
    """The first message-summary NOTIFY for the phone's missed-call mailbox saying Messages-Waiting: waiting."""
    end = time.time() + timeout
    while time.time() < end:
        for m in list(notifies):
            body = m.body.decode(errors="replace")
            if (m.get("event").lower().startswith("message-summary")
                    and re.search(rf"(?im)^messages-waiting:\s*{waiting}\b", body)
                    and re.search(rf"(?im)^message-account:.*\b{number}-missed@", body)):
                notifies.remove(m)
                return m
        time.sleep(0.2)
    return None


def main() -> int:
    srv = http.server.ThreadingHTTPServer(("127.0.0.1", 8099), Alerts)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    api = Api()
    for _ in range(60):
        try:
            if api.call("GET", "/api/health")[0] == 200:
                break
        except OSError:
            pass
        time.sleep(1)
    api.ok("POST", f"/api/first-login/{os.environ['E2E_CODE']}", {"password": PW})
    api.ok("POST", "/api/session", {"email": os.environ["E2E_EMAIL"], "password": PW})
    a = api.ok("POST", "/api/phones")["number"]
    b = api.ok("POST", "/api/phones")["number"]
    for x, y in ((a, b), (b, a)):
        api.ok("PUT", f"/api/accounts/{x}/grants/{y}", {"can_call": True, "can_receive": True})
    pw = {n: api.ok("POST", f"/api/accounts/{n}/credentials")["password"] for n in (a, b)}
    cert = {n: phone_certificate(api, n) for n in (a, b)}

    # Tests: DS-SEC-002 (tls-front-door) [FR-SEC-009] (no SIP listener on 5060)
    try:
        socket.create_connection(("127.0.0.1", 5060), timeout=2).close()
        tcp = False
    except OSError:
        tcp = True
    u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    u.settimeout(2)
    u.sendto(b"OPTIONS sip:x@127.0.0.1 SIP/2.0\r\nVia: SIP/2.0/UDP 127.0.0.1:5999;branch=z9hG4bKe2e\r\n"
             b"From: <sip:e2e@127.0.0.1>;tag=1\r\nTo: <sip:x@127.0.0.1>\r\nCall-ID: e2e\r\nCSeq: 1 OPTIONS\r\n"
             b"Max-Forwards: 70\r\nContent-Length: 0\r\n\r\n", ("127.0.0.1", 5060))
    try:
        u.recv(4096)
        udp = False
    except OSError:
        udp = True
    check("no SIP on 5060 (TCP or UDP)", tcp and udp, f"tcp refused={tcp}, udp silent={udp}")

    # Tests: DS-SEC-002 (tls-front-door) [FR-SEC-008] (no ChalkPhone certificate, no SIP)
    ok, why = refused_without(None, None, a, pw[a])
    check("no client certificate: nothing answers", ok, why)
    ok, why = refused_without(f"{WORK}/other/stranger.crt", f"{WORK}/other/stranger.key", a, pw[a])
    check("a certificate from another CA: nothing answers", ok, why)
    # Tests: DS-SEC-002 (tls-front-door) [FR-SEC-008] (the root never vouches for a phone: a certificate chained to it through the issuing CA, sent with that CA, is refused)
    ok, why = refused_without(f"{WORK}/rooted/chain.crt", f"{WORK}/rooted/rooted.key", a, pw[a])
    check("a certificate under the ChalkPhone root, not the phone CA: nothing answers", ok, why)

    try:
        ua_a, ua_b = UA(a, pw[a], *cert[a]), UA(b, pw[b], *cert[b])
    except (ssl.SSLError, OSError) as e:
        # A certificate the client can't even load (a broken key) or a handshake that fails: everything after
        # needs both phones connected, so stop here with a count rather than a traceback.
        check("phones connect with their certificates", False, f"{type(e).__name__}: {e}")
        return summary()
    check("server certificate checks out against the ChalkPhone root and its name", True)
    # Tests: DS-SEC-001 (sip-access) [FR-SEC-002] (the certificate is a gate, not an identity: the password still counts)
    wrong = UA(a, "not the password", *cert[a])
    code = wrong.register()
    wrong.close()
    check("right certificate, wrong password: refused", code in (401, 403), f"REGISTER got {code}")
    check("phones register over mutual TLS", ua_a.register() == 200 and ua_b.register() == 200)

    seen: list[Msg] = []
    notifies_b: list[Msg] = []
    answer_calls(ua_b, seen, notifies_b)
    # Tests: DS-SEC-002 (tls-front-door) [FR-SEC-010] (an offer without SRTP is refused before it reaches anyone)
    r, state = ua_a.invite(b, sdp(crypto=False))
    if state:
        ua_a.bye(state)
    check("a call offer without SRTP is refused", (r is None or r.code >= 300) and not seen,
          f"caller got {r.code if r else 'nothing'}, callee saw {len(seen)} INVITE(s)")
    r, state = ua_a.invite(b, sdp(crypto=True))
    both = bool(r and r.code == 200 and srtp_sdp(r.body) and seen and srtp_sdp(seen[-1].body))
    check("an SRTP call connects, SRTP on both legs", both,
          f"caller got {r.code if r else 'nothing'}, callee saw {len(seen)} INVITE(s)")
    if state:
        bye = ua_a.bye(state)
        check("hang up", bool(bye and bye.code == 200), f"BYE got {bye.code if bye else 'nothing'}")

    # Tests: DS-SEC-002 (tls-front-door) [FR-SEC-004] (turned off: no registration, no calls; on again: both)
    api.ok("PUT", f"/api/accounts/{b}/enabled", {"enabled": False})
    t0 = time.time()
    code = ua_b.register()
    check("turned off: REGISTER refused at once", code == 403 and time.time() - t0 < 5, f"REGISTER got {code}")
    n = len(seen)
    r, state = ua_a.invite(b, sdp(crypto=True))
    if state:
        ua_a.bye(state)
    check("turned off: calls to it are refused", len(seen) == n and (r is None or r.code >= 300),
          f"caller got {r.code if r else 'nothing'}")
    api.ok("PUT", f"/api/accounts/{b}/enabled", {"enabled": True})
    check("turned on again: registers with no new setup", ua_b.register() == 200)

    # Tests: DS-OPS-001 (operations) [FR-OPS-005] (the operator hears when a registered phone stops registering, and when it's back)
    time.sleep(3)  # the watch sees it registered
    ua_b.register(expires=0)
    msg = wait_alert(f"phone {b} hasn't been registered", 20)
    check("a phone that stops registering is reported", msg is not None, msg or "no alert in 20 s")
    ua_b.register()
    msg = wait_alert(f"phone {b} is registered again", 10)
    check("and reported again when it's back", msg is not None, msg or "no alert in 10 s")

    # Tests: DS-CAL-001 (dialplan) [FR-CAL-025, FR-CAL-026] (a call to an offline phone is a missed call, and the phone hears of it when it registers)
    ua_b.register(expires=0)
    r, state = ua_a.invite(b, sdp(crypto=True))
    if state:
        ua_a.bye(state)
    notifies_b.clear()
    ua_b.register()
    shown = wait_mwi(notifies_b, b, "yes", 15)
    check("a call to an offline phone is a missed call, shown once it registers", shown is not None,
          "" if shown else "no message-summary NOTIFY saying yes for its -missed mailbox in 15 s"
          + (f" (got {len(notifies_b)} other NOTIFY)" if notifies_b else ""))

    # Tests: DS-CAL-001 (dialplan) [FR-CAL-027, FR-CAL-028] (`missed` calls back the missed caller, the caller's number comes back as PAI, and the light clears)
    seen_a: list[Msg] = []
    answer_calls(ua_a, seen_a)
    notifies_b.clear()  # only a NOTIFY sent after the callback counts as clearing it
    r, state = ua_b.invite("missed", sdp(crypto=True))
    pai = r.get("p-asserted-identity") if r else ""
    check("dialling `missed` calls back the missed caller", bool(r and r.code == 200 and seen_a),
          f"got {r.code if r else 'nothing'}, caller saw {len(seen_a)} INVITE(s)")
    check("the callback's answer names the real number (P-Asserted-Identity)", re.search(rf"[:<]{a}@", pai or "") is not None,
          f"P-Asserted-Identity: {pai or '(none)'}")
    if state:
        ua_b.bye(state)
    cleared = wait_mwi(notifies_b, b, "no", 10)
    check("the callback clears the missed call", shown is not None and cleared is not None,
          "" if shown and cleared else
          "never shown, so nothing to clear" if shown is None else "no NOTIFY saying no in 10 s after the callback")
    r, state = ua_b.invite("missed", sdp(crypto=True))
    if state:
        ua_b.bye(state)
    check("with nothing missed, `missed` goes nowhere", r is None or r.code >= 300, f"got {r.code if r else 'nothing'}")

    ua_a.close()
    ua_b.close()
    return summary()


def summary() -> int:
    print(f"\n{results.count(True)} passed, {results.count(False)} failed")
    return 0 if all(results) else 1


if __name__ == "__main__":
    sys.exit(main())
