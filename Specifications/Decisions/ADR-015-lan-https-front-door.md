# ADR-015: v1 Web App on the LAN over HTTPS, Behind Caddy

## Status
Accepted (2026-11-14). Narrows [FR-SEC-006](../Requirements/domain/security-and-privacy.md#2-exposure) with two listed exceptions. An internet‑facing server's web app follows [ADR-016](ADR-016-public-web-app.md) instead (2026‑12‑23).

## Context
v1 of the parent web app runs on the home LAN, not the internet. Plain HTTP was the first choice, but browsers allow Web Serial only in a secure context (HTTPS, or `localhost`), so browser phone setup ([ADR-013](ADR-013-phone-setup-from-browser.md), [FR-PHN-019](../Requirements/domain/phone-device.md#7-setup)) would fail from a LAN address. `Secure` session cookies also need HTTPS. A certificate every parent device trusts with no setup has to come from a public CA, for a public name.

## Decision
1. **Caddy terminates HTTPS** in front of the web service, which listens on loopback only. Caddy also redirects HTTP to HTTPS.
2. **The certificate is from Let's Encrypt**, for a public DNS name of the home (dynamic DNS is fine), using the **HTTP‑01** challenge. Port 80 is forwarded from the internet to Caddy **only while a certificate is issued or renewed**, then closed again.
3. **LAN devices reach the app by that public name** through the router's hairpin NAT: an internet port is forwarded to Caddy's HTTPS port. Hairpinned requests arrive from the home's own public address, so Caddy serves only that address and private addresses; every other source gets 403 and the connection closed. A timer re‑resolves the name and updates the allowed address when it changes.
4. **Internet protection is still deferred** (rate limits, second factor, [management.md §7](../Requirements/domain/management.md#7-deferred)). This ADR doesn't make the app public.

## Alternatives

| Option | Why not (for v1) |
|---|---|
| Plain HTTP on the LAN | No Web Serial from a LAN address, no `Secure` cookies |
| Let's Encrypt DNS‑01 for an owned domain | Best: no open port ever, and an internet‑facing server needs a domain anyway. Deferred: costs a domain and a DNS API; the home's dynamic DNS name has no API for TXT records |
| Own local CA | Every parent device must install and trust the root, which is awkward on phones |
| Rust service terminates TLS itself | Reloading certificates, redirects and headers become ours to maintain; Caddy also gives the hosted service a place for rate limits later |
| No hairpin port, hosts‑file entries instead | Works on desktops only; phones' browsers can't be given the mapping |

## Consequences
- [FR-SEC-006](../Requirements/domain/security-and-privacy.md#2-exposure) gains two exceptions: port 80 during issuance, and the hairpin HTTPS port, which completes a TLS handshake with anyone but serves only the home. Both should run on a server isolated from the rest of the LAN.
- **Renewal is manual:** port 80 must be reopened before the certificate expires (Caddy starts renewing at about two thirds of its life). A missed window takes the app offline until it is renewed.
- An internet‑facing server uses an owned domain and DNS‑01 instead ([ADR-007](ADR-007-internet-facing-mutual-tls.md)); Caddy stays.
- Details: [deployment.md §2](../Architecture/deployment.md#2-lan-only), [web-app.md](../Design/frontend/web-app.md).
