# ADR-007: Internet‑Facing Servers Behind Mutual TLS

## Status
Accepted (2026-10-28). Supersedes an earlier idea of port‑forwarding SIP to a host on the home network.

## Context
Phones and parents' mobiles should work from anywhere, without strangers reaching Asterisk's SIP parser and without putting a home network within reach of the internet. Port‑forwarding SIP to a host at home was dropped: an internet‑facing bug would put an attacker on the home LAN next to family data, and home networks often can't isolate one server from the family's other devices.

## Decision
- **Where:** an internet‑facing server runs outside any home network (a small cloud host), never on a home LAN ([FR-SEC-007](../Requirements/domain/security-and-privacy.md#2-exposure)).
- **Front door:** SIP over TLS on 5061 with **mutual TLS** (client certificates required). No 5060.
- **Audio:** SRTP (SDES keys inside TLS) and `strictrtp`.
- **Identity:** a hostname, never an IP. Server cert from Let's Encrypt via DNS‑01; client certs from a private ChalkPhone CA, one per device.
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
- Linphone must accept a client certificate through remote provisioning; that is the first thing to prove, and it gates the rest.
- Revocation is "disable the account" until something better is found.
- Details: [tls-and-srtp.md](../Design/backend/tls-and-srtp.md), [deployment §3](../Architecture/deployment.md#3-internet-facing).
