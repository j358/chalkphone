# Decisions

**WHY**: architectural decisions (ADR) and dated design explorations (DES).

- **`ADR-NNN-kebab-case.md`**: permanent decisions, referenced by number. Context, decision, alternatives, consequences. A decision that changes existing behaviour gets an ADR **before** implementation.
- **`DES-YYYY-MM-DD-kebab-case.md`**: point‑in‑time findings or design explorations. May be superseded.
- No language‑specific code; reference code by path.
- Superseding: set the old record's status to "Superseded by ADR‑NNN"; never delete it.

| Record | Title | Status |
|---|---|---|
| [ADR-001](ADR-001-sip-and-rtp.md) | SIP and RTP for signalling and media | Accepted |
| [ADR-002](ADR-002-asterisk-pjsip-realtime.md) | Asterisk 22 LTS with PJSIP realtime from PostgreSQL | Accepted |
| [ADR-003](ADR-003-g722-wideband-codec.md) | G.722 wideband, G.711 fallback | Accepted |
| [ADR-004](ADR-004-custom-sip-user-agent.md) | A small custom SIP user agent on ESP‑IDF | Accepted |
| [ADR-005](ADR-005-management-app-stack.md) | Management app: Rust, PostgreSQL, React SPA | Accepted |
| [ADR-006](ADR-006-lan-only-server.md) | A LAN‑only server first | Accepted; internet‑facing servers follow ADR‑007 |
| [ADR-007](ADR-007-internet-facing-mutual-tls.md) | Internet‑facing servers behind mutual TLS | Accepted |
| [ADR-008](ADR-008-server-maps-dialled-digits.md) | The phone sends digits as typed; the server maps them | Accepted; numbering amended by ADR‑011 |
| [ADR-009](ADR-009-light-sdd-process.md) | A light version of Spec‑Driven Development | Accepted |
| [ADR-010](ADR-010-rename-to-chalkphone.md) | Rename KidPhone to ChalkPhone; pin persisted identifiers | Accepted |
| [ADR-011](ADR-011-one-network-per-server.md) | One network per server, with consent from both households | Accepted |
| [ADR-012](ADR-012-minimal-account-data.md) | Minimal account data: hashed email, encrypted names | Accepted; reset email amended by ADR‑014 |
| [ADR-013](ADR-013-phone-setup-from-browser.md) | Phones are set up from the browser over USB | Accepted |
| [ADR-014](ADR-014-admin-managed-households.md) | Households are created by a server admin; no email | Accepted |
| [ADR-015](ADR-015-lan-https-front-door.md) | v1 web app on the LAN over HTTPS, behind Caddy | Accepted; internet‑facing servers follow ADR‑016 |
| [ADR-016](ADR-016-public-web-app.md) | The parents' web app on the internet, on 443 | Accepted |
| [ADR-017](ADR-017-contacts-apps-over-wireguard.md) | Contacts' apps reach an internet‑facing server over WireGuard | Accepted |
| [ADR-018](ADR-018-firmware-from-the-browser.md) | Firmware is installed and updated from the browser over USB | Accepted |
| [ADR-019](ADR-019-server-notifies-phones-over-sip.md) | The server notifies phones with SIP NOTIFY on their existing connection | Accepted |
| [DES-2026-10-12](DES-2026-10-12-handset-selection.md) | Handset selection and the AGC gain ceiling | Current |
