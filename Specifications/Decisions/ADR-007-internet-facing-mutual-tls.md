# ADR-007: Internet‑Facing Servers Behind Mutual TLS

## Status
Accepted (2026-10-28), amended 2026-12-22 (see [Amendments](#amendments)). Supersedes an earlier idea of port‑forwarding SIP to a host on the home network.

## Context
Phones and parents' mobiles should work from anywhere, without strangers reaching Asterisk's SIP parser and without putting a home network within reach of the internet. Port‑forwarding SIP to a host at home was dropped: an internet‑facing bug would put an attacker on the home LAN next to family data, and home networks often can't isolate one server from the family's other devices.

## Decision
- **Where:** outside any home network (a small cloud host), or in an isolated segment of one that meets [FR-SEC-007](../Requirements/domain/security-and-privacy.md#2-exposure) (amended 2026‑12‑22).
- **Front door:** SIP over TLS on 5061 with **mutual TLS** (client certificates required). No 5060.
- **Audio:** SRTP (SDES keys inside TLS) and `strictrtp`.
- **Identity:** a hostname. Server and client certificates both from a private ChalkPhone CA, one client certificate per device (amended 2026‑12‑22).
- **Build:** one provisioning script takes a bare Debian image to a running server ([FR-OPS-003](../Requirements/domain/operations.md#2-rebuild)).

## Alternatives (what an unauthenticated packet reaches)

| Option | Stranger reaches | Notes |
|---|---|---|
| WireGuard only | nothing | Strongest, but every iPhone keeps a VPN on. **Fallback** if mutual TLS fails with Linphone |
| **Mutual TLS, no 5060** | **the TLS handshake** | **Chosen.** No VPN app; mbedTLS supports client certs |
| TLS + password | Asterisk's SIP parser | Encryption without less exposure |
| Plain UDP 5060 | everything, plus scanners | Never |

A public SIP provider can't demand client certificates; ChalkPhone can, because it only serves devices we issue.

## Consequences
- Firmware needs TLS, SNTP, NVS settings, keepalives and SRTP ([sip-user-agent §4](../Design/phone-client/sip-user-agent.md#4-internet-facing-changes)).
- Linphone had to accept a client certificate through remote provisioning. It can't (see [Amendments](#amendments)), so parents' mobiles need another route.
- Revocation is "disable the account" until something better is found.
- Accounts follow a server‑wide mode, `lan` or `internet`; internet mode requires mutual TLS and SRTP on every account.
- Details: [tls-and-srtp.md](../Design/backend/tls-and-srtp.md), [deployment §3](../Architecture/deployment.md#3-internet-facing).

## Amendments

**2026‑12‑22: the server certificate comes from the ChalkPhone CA, not Let's Encrypt.** Every device the server accepts is set up by us, so each one can be given the ChalkPhone root at setup at no extra cost. That removes the owned domain, the DNS API and the renewal timer from SIP. A public CA would add no trust for devices that must already hold our client certificate. Let's Encrypt stays for the web app ([ADR-015](ADR-015-lan-https-front-door.md)).

**2026‑12‑22: a home network is allowed, isolated.** Mutual TLS and SRTP make the SIP front door safe to expose; what's left is what a compromised server could reach. FR-SEC-007 now sets the conditions for running on a home network: an isolated segment enforced by the network, only the service ports forwarded, administration only over a VPN, and a reachability test before forwarding ([tls-and-srtp §6](../Design/backend/tls-and-srtp.md#6-isolation-from-home-networks)).

**2026‑12‑23: the root CA key may stay on the server, encrypted.** There is no second safe place for it yet, so the owner chose to keep it on the server, encrypted under a passphrase that is never stored there and out of every service's reach ([FR-SEC-013](../Requirements/domain/security-and-privacy.md#4-provisioning-secrets), [tls-and-srtp §3](../Design/backend/tls-and-srtp.md#3-pki)). The chain stays two‑tier. Accepted risk: a compromised server gives away the issuing key at once, and the root too if the passphrase is captured while being typed (once every few years). Recovery is then a new root, and every phone set up again with it. Keeping the root off the server stays the aim. Replacing only the issuing CA would not be enough: tested the same day, a stolen phone certificate sent with the old issuing CA's (public) certificate still chains to the root and is accepted ([tls-and-srtp §3](../Design/backend/tls-and-srtp.md#3-pki), Revocation).

**2026‑12‑24: contacts' apps use the WireGuard fallback.** Phones keep mutual TLS; contacts' apps, which can't present a certificate, reach SIP through the server's WireGuard tunnel ([ADR-017](ADR-017-contacts-apps-over-wireguard.md), proposed).

**2026‑12‑23: phones' certificates come from a phone CA of their own.** Tested on the internet‑mode test server: with phones' certificates from the issuing CA and Asterisk trusting the root, replacing the issuing CA did not revoke, because a stolen certificate sent with the old issuing CA's public certificate still chained to the root. Now a self‑signed phone CA, separate from the root, signs phones' certificates, and Asterisk trusts it alone; the root and the issuing CA vouch only for the server. Replacing the phone CA cuts off every phone certificate, stolen ones included, and each phone is set up again; the root on the phones stays. The owner chose this over a new root for every revocation ([tls-and-srtp §3](../Design/backend/tls-and-srtp.md#3-pki)).

**2026‑12‑22: Linphone can't present a client certificate.** liblinphone reads a client certificate and key only as file paths (`client_cert_chain`, `client_cert_key`), and provisioning XML can only set config strings. Linphone for iOS has no certificate import or setting. This comes from a source review of liblinphone and linphone‑iphone `master`, and the app's account screens. The gate above fails. Kids' phones keep mutual TLS. Parents' mobiles on an internet‑facing server are **paused**; the likely route is the WireGuard fallback *(TBD, new ADR)*.
