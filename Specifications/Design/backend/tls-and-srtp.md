# Internet‑Facing Front Door: Mutual TLS and SRTP (DS-SEC-002)

> **Realises:** [FR-SEC-004, FR-SEC-007 to FR-SEC-011, FR-SEC-013](../../Requirements/domain/security-and-privacy.md)
>
> **Decision basis:** [ADR-007 Internet‑facing servers behind mutual TLS](../../Decisions/ADR-007-internet-facing-mutual-tls.md)
>
> **Status:** partial. `scripts/pki.sh` makes the root CA, issuing CA, server and bench device certificates, and Asterisk's `SIP_TLS=mutual` mode loads them (5060 still open). Not yet: CSR signing for phones, SRTP, closing 5060, the Let's Encrypt server certificate.

## 1. Transport

- One PJSIP transport: **TLS on 5061**, `method=tlsv1_2` or newer. No UDP or TCP 5060 ([FR-SEC-009](../../Requirements/domain/security-and-privacy.md#2-exposure)).
- `verify_client=yes`, `require_client_cert=yes`, `ca_list_file` = the ChalkPhone CA. A stranger's connection fails in the handshake, before PJSIP parses anything ([FR-SEC-008](../../Requirements/domain/security-and-privacy.md#2-exposure)).
- `cert_file`/`priv_key_file` = a Let's Encrypt certificate for `sip.<domain>`, issued by DNS‑01 (no open port needed), renewed by a timer that also reloads Asterisk.
- **Until the server has a domain (testing on a LAN),** the server certificate comes from the issuing CA (`pki.sh server`, names and IPs as SANs), so devices trust the ChalkPhone root for the server too. `ca_list_file` holds the issuing CA and the root.
- Behind a cloud host's 1:1 NAT: `external_signaling_address`, `external_media_address`, `local_net`.

**Mutual TLS is the gate, not the identity.** Each endpoint keeps its random SIP password, so a leaked certificate alone gives no calls.

## 2. PKI

| Item | Detail |
|---|---|
| ChalkPhone root CA | Made once by `scripts/pki.sh root`, ECDSA P‑256, key encrypted with a passphrase. Key kept off the server, in a password manager or offline ([FR-SEC-013](../../Requirements/domain/security-and-privacy.md#4-provisioning-secrets)). Valid 10 years. Signs only issuing CAs |
| Issuing CA | Key on the server; signs device certificates during setup ([ADR-013](../../Decisions/ADR-013-phone-setup-from-browser.md)). Valid 1–2 years. Replacing it (signed by the root) is the bulk revocation path. `ca_list_file` trusts the root |
| Device certificate | One per device (each phone and each parent app). `CN` names the device and its account, e.g. `CN=chalkphone-201`. ECDSA P‑256. Valid 2–3 years |
| Phone | Key pair made on the phone; certificate request out and certificate back over USB serial during browser setup. The key never leaves the phone ([FR-SEC-019](../../Requirements/domain/security-and-privacy.md#4-provisioning-secrets), [device-setup.md](../phone-client/device-setup.md)) |
| Linphone | Certificate and key delivered by remote provisioning XML. **The first thing to prove.** If it can't, the fallback is WireGuard for iPhones |
| Revocation | PJSIP has no CRL option. A lost device: disable its SIP account, which stops calls within 5 s ([FR-SEC-004](../../Requirements/domain/security-and-privacy.md#1-accounts)); its certificate only reaches the TLS layer until the CA is rotated |

## 3. Media

- **SRTP with SDES** keys exchanged inside the TLS‑protected SIP: `media_encryption=sdes` on every endpoint ([FR-SEC-010](../../Requirements/domain/security-and-privacy.md#3-privacy-of-calls)). SRTP also authenticates each packet before Asterisk decodes it.
- **`strictrtp=yes`**: drop media from anyone but the negotiated source ([FR-SEC-011](../../Requirements/domain/security-and-privacy.md#3-privacy-of-calls)).

## 4. Nothing at home

An internet‑facing server runs off the home network, and nothing at home is forwarded to it ([FR-SEC-007](../../Requirements/domain/security-and-privacy.md#2-exposure)). A server that has to run at home and be reachable needs its own ADR: at the least an isolated network segment, with WireGuard as the only forwarded port.

## 5. Verification plan

| Check | How |
|---|---|
| No cert → refused | `openssl s_client` without `-cert` fails the handshake |
| No 5060 | `nmap -sU -sT -p 5060` from outside shows closed |
| Audio encrypted | Packet capture during a call shows no readable RTP |
| Disable stops calls | Disable an account mid‑registration; its next request is refused within 5 s |
