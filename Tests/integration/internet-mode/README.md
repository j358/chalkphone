# Internet-mode end-to-end test

Checks a server in `SIP_MODE=internet` against the verification plan in [tls-and-srtp §7](../../../Specifications/Design/backend/tls-and-srtp.md#7-verification-plan). It uses the published images, the compose file and the Asterisk config from this checkout:

- no SIP on 5060, over TCP or UDP;
- no SIP at all without a ChalkPhone client certificate, with one from another CA, or with one chained to the ChalkPhone root instead of the phone CA (sent with its CA);
- the server's certificate checks out against the ChalkPhone root and its name;
- the right certificate with the wrong password is still refused;
- phones get their certificates from the setup endpoint, keeping their own key's curve, and register over mutual TLS;
- a call without SRTP is refused before it reaches anyone, and a call with SRTP connects with SRTP on both legs;
- a turned-off account can't register or be called, and registers again once turned on;
- a phone that stops registering is reported to the alert URL, and again when it's back (FR-OPS-005);
- a call to an offline phone is a missed call: the phone gets a message‑waiting NOTIFY for its `-missed` mailbox when it registers, dialling `missed` calls the caller back with their number in P‑Asserted‑Identity, and the light clears (ADR-019).

```sh
Tests/integration/internet-mode/run.sh            # images for this checkout's commit
Tests/integration/internet-mode/run.sh ed7bfcd    # or a given tag
KEEP=1 Tests/integration/internet-mode/run.sh     # leave the stack up to look around
PKI_CURVE=P-256 Tests/integration/internet-mode/run.sh   # every key P-256 (default P-384), the phones' own included
```

Without git on the host, give the tag or set `IMAGE_TAG`.

It needs Docker with Compose 2.24 or newer (for `!reset`). Each run uses a throwaway PKI and a fresh database in compose project `chalkphone-e2e`. The whole stack shares one network namespace and publishes nothing on the host, so it can run beside a live stack. The test client (`e2e.py`) is Python's standard library plus `openssl`: a minimal SIP‑over‑TLS user agent, not a phone, so it checks signalling and the SDP, not audio.
