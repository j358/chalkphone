# Internet‑Facing Front Door: Mutual TLS and SRTP (DS-SEC-002)

> **Realises:** [FR-SEC-004, FR-SEC-007 to FR-SEC-011, FR-SEC-013, FR-SEC-019](../../Requirements/domain/security-and-privacy.md)
>
> **Decision basis:** [ADR-007 Internet‑facing servers behind mutual TLS](../../Decisions/ADR-007-internet-facing-mutual-tls.md)
>
> **Status:** partial. Built on the server: `scripts/pki.sh`; the server modes (Asterisk transports and RTP range, accounts' transport and SRTP); turning accounts off; signing phones' certificate requests and the setup page's `CSR` and `SET cert` steps; the expiry warning. Tested end to end in internet mode by [`Tests/integration/internet-mode`](../../../Tests/integration/internet-mode/README.md), which passes on arm64. Not yet: the phone's side (key and request, certificate, verifying the server, SRTP), and a test that media from anyone but the negotiated source is dropped ([FR-SEC-011](../../Requirements/domain/security-and-privacy.md#3-privacy-of-calls)).

## 1. Server modes

One setting per server, `SIP_MODE` in `.env`, read by both Asterisk and the web service. No mixed modes on one server.

| | `lan` (default) | `internet` |
|---|---|---|
| UDP and TCP 5060 | Open | **None** ([FR-SEC-009](../../Requirements/domain/security-and-privacy.md#2-exposure)) |
| TLS on 5061 | Optional: `SIP_TLS=yes` (test, any certificate) or `mutual` (rehearsal) | **Mutual TLS, required** |
| SRTP | Optional: `SIP_SRTP=yes` | **Required** |
| Accounts' transport | Not fixed: Asterisk follows each device's registration (UDP, TCP or TLS) | TLS |
| Phones set up for | UDP 5060 | TLS 5061 |

Accounts follow the mode. The web service writes each account's transport and media encryption when it creates the account, and brings every existing account into line when it starts. A mode change is an `.env` edit and a restart of both services.

`strictrtp=yes` in both modes ([§4](#4-media)).

## 2. Transport

- **Internet mode:** one PJSIP transport, **TLS on 5061**, `method=tlsv1_2` or newer. No UDP or TCP 5060 ([FR-SEC-009](../../Requirements/domain/security-and-privacy.md#2-exposure)).
- `verify_client=yes`, `require_client_cert=yes`, `ca_list_file` = the phone CA alone ([§3](#3-pki)), never the root. A stranger's connection fails in the handshake, before PJSIP parses anything ([FR-SEC-008](../../Requirements/domain/security-and-privacy.md#2-exposure)).
- **Server certificate from the issuing CA** (`pki.sh server`; [ADR-007](../../Decisions/ADR-007-internet-facing-mutual-tls.md) as amended). Its names are the server's hostname, plus its IP if devices use one. Every device we serve is set up by us, so each one trusts the ChalkPhone root and checks the name. No owned domain, DNS API or renewal timer is needed. The web app's certificate is separate (Let's Encrypt, [ADR-015](../../Decisions/ADR-015-lan-https-front-door.md)).
- **The phone verifies the server** against the ChalkPhone root and its server setting, both received during setup ([device-setup.md](../phone-client/device-setup.md); the setting's protocol key is the firmware's to define).
- Behind a cloud host's 1:1 NAT: `external_signaling_address`, `external_media_address`, `local_net`.

**Mutual TLS is the gate, not the identity.** Each endpoint keeps its random SIP password, so a leaked certificate alone gives no calls.

## 3. PKI

| Item | Detail |
|---|---|
| ChalkPhone root CA | Made once by `scripts/pki.sh root`, ECDSA P‑384, key encrypted with a passphrase. The key may stay on the server, encrypted, in a directory only root can read and outside the stack: never mounted into a container, never in an image, never in the issuing CA's directory. The passphrase is never on the server: the operator keeps it in a password manager and types it only to sign a new issuing CA, every few years. The root vouches only for the server: phones check the server against it, and Asterisk never trusts it for phones. The encrypted key goes into the off‑server backup ([FR-SEC-013](../../Requirements/domain/security-and-privacy.md#4-provisioning-secrets), [ADR-007](../../Decisions/ADR-007-internet-facing-mutual-tls.md#amendments)). Valid 10 years. Signs only issuing CAs |
| Issuing CA | Signed by the root, valid 5 years. Signs only the server's certificate, so its key is used every 825 days or so and needs no service to read it: keep it with the root's, never in the phone CA's directory |
| Phone CA | `scripts/pki.sh phone-ca`: self‑signed, separate from the root, ECDSA P‑384, valid 5 years. Its key is a file mounted read‑only into the web container, like the email pepper; the web service signs phones' certificate requests with it during setup ([ADR-013](../../Decisions/ADR-013-phone-setup-from-browser.md)) and refuses to start with a phone CA that isn't self‑signed or is the root. Asterisk's `ca_list_file` holds it alone. Phones never receive it. No certificate it signs outlives it |
| Server certificate | From the issuing CA ([§2](#2-transport)). Valid 825 days |
| Phone certificate | From the phone CA. `CN=chalkphone-<number>`, ECDSA P‑384 (P‑256 from phones whose firmware predates P‑384), valid 3 years. The number is for logs only: Asterisk can't tie the certificate to the SIP login, so it gates and doesn't identify. Key pair made on the phone; certificate request out and certificate back over USB serial during setup. The key never leaves the phone ([FR-SEC-019](../../Requirements/domain/security-and-privacy.md#4-provisioning-secrets), [device-setup.md](../phone-client/device-setup.md)) |
| Renewal | Set the phone up again over USB. The web app shows each phone's certificate expiry and warns from 60 days before it |
| Contacts' mobiles | No certificate. Linphone for iOS can't load a client certificate: provisioning XML only takes file paths, and the app has no import or setting (source review of liblinphone and linphone‑iphone `master`, 2026‑12‑22). Contacts' apps reach SIP through the server's WireGuard tunnel instead ([wireguard.md](wireguard.md), [ADR-017](../../Decisions/ADR-017-contacts-apps-over-wireguard.md)) |
| Curves | P‑384 by default: `pki.sh` makes P‑384 keys (`PKI_CURVE=P-256` for P‑256), and the setup page asks the phone for a P‑384 key when its firmware supports it (`CSR p384`). The web service signs P‑256 or P‑384 phone requests, so P‑256 chains and phones keep working. Each signature's hash follows the signer's curve (SHA‑384 for P‑384). Measured on an ESP32‑S3 without PSRAM against an internet‑mode server, 5 runs each: TCP and TLS handshake 1.0–1.1 s all P‑256, 1.6–1.7 s with P‑384 CAs, 1.65–1.75 s all P‑384; lowest free RAM during it 41–45 KB in every case. Handshakes happen only at boot and on reconnect |
| Revocation | PJSIP has no CRL option. A lost device: disable its account ([§5](#5-disabling-an-account)); its certificate still passes the TLS handshake, but the SIP password is checked after it. **Every phone at once: replace the phone CA** (`pki.sh phone-ca`, then `pki.sh asterisk`, then restart web and Asterisk) and set every phone up again; the root on the phones doesn't change. A certificate from the old phone CA is refused alone and sent with the old CA, because that CA is self‑signed and no longer trusted. Why a CA of their own: when phones' certificates came from the issuing CA and Asterisk trusted the root, a stolen certificate sent with the old issuing CA's public certificate still chained to the root after the issuing CA was replaced (tested 2026‑12‑23 on the internet‑mode test server: refused alone, accepted with the old issuing CA) |

## 4. Media

- **SRTP with SDES** keys exchanged inside the TLS‑protected SIP: `media_encryption=sdes` on every endpoint ([FR-SEC-010](../../Requirements/domain/security-and-privacy.md#3-privacy-of-calls)). SRTP also authenticates each packet before Asterisk decodes it.
- **Required, not optimistic** in internet mode (`media_encryption_optimistic=no`): an offer without SRTP is refused, so a call never silently falls back to clear audio.
- On a LAN‑only server with `SIP_SRTP=yes`, the SDES keys travel in clear SIP unless TLS is on. That's for testing the phones' SRTP, not for privacy.
- **`strictrtp=yes`**: drop media from anyone but the negotiated source ([FR-SEC-011](../../Requirements/domain/security-and-privacy.md#3-privacy-of-calls)).

## 5. Disabling an account

The only revocation there is, so it ships with mutual TLS ([FR-SEC-004](../../Requirements/domain/security-and-privacy.md#1-accounts)).

- **Who:** a parent, for their household's phones and contacts; the admin, for any account.
- **Calls:** the dialplan's views already exclude disabled accounts ([data-model §3](../database/data-model.md#3-dialplan-views)), so the next call either way is refused.
- **Registration:** a trigger on `app.accounts.enabled` sets the account's `ps_aors.max_contacts` to 0, so its next REGISTER is refused. Re‑enabling sets it back to 1.
- **What lingers:** the current registration lapses at its expiry, and an open TLS connection stays up, but every request on it is refused. Asterisk can't close one inbound connection.
- Re‑enabling needs no new credentials or certificate.

## 6. Isolation from home networks

An internet‑facing server shares no network with household devices except through an isolated segment ([FR-SEC-007](../../Requirements/domain/security-and-privacy.md#2-exposure)). A server off the home network (a cloud host) meets this by default. One on a home network meets it only with an isolated segment enforced by the network, only the service ports forwarded, administration only over a VPN, and the server's own firewall as a second layer. Before any port is forwarded there:

- the server runs in internet mode (mutual TLS and SRTP);
- only 5061, the RTP range and the HTTPS front door are forwarded;
- the gateway is hardened: admin credentials set, remote management off, current firmware;
- the server follows its public address when it changes, since home connections often have dynamic addresses;
- its clock is synced before TLS services start (small boards often have no real‑time clock).

Accepted risks: the home connection and power are a single point of failure for every household on the server, upload bandwidth is shared with the home, and the isolation is only as good as the router's implementation, hence the reachability test. A separate firewall device in front of the server is an equivalent, stronger way to isolate it.

## 7. Verification plan

| Check | How |
|---|---|
| No cert → refused | `openssl s_client` without `-cert` fails the handshake |
| No 5060 | `nmap -sU -sT -p 5060` from outside shows closed |
| Audio encrypted | Packet capture during a call shows no readable RTP |
| No SRTP → refused | A call offer without SDES gets 488 in internet mode |
| Disable stops calls | Disable an account mid‑registration; its next call and its next REGISTER are refused within 5 s |
| Certificates don't outlive the issuer | Sign a request near the phone CA's expiry; the certificate ends when the CA does |
| The root never vouches for a phone | A client certificate under the root (via the issuing CA), sent with that CA, is refused (internet‑mode end‑to‑end test) |
| Replacing the phone CA revokes | After replacing it, an old phone certificate is refused alone and sent with the old phone CA; a new one is accepted |
