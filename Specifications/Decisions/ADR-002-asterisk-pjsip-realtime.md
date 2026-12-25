# ADR-002: Asterisk 22 LTS with PJSIP Realtime from PostgreSQL

## Status
Accepted (2026-10-03). Reaffirmed for internet‑facing servers (2026-10-28).

## Context
The SIP server must take accounts and allow‑lists from a web app without reloads, and let the web app place calls.

## Decision
**Asterisk 22 LTS** with **PJSIP realtime** from PostgreSQL. The web app writes account rows and Asterisk reads them on demand. ARI (REST + WebSocket) lets the web app place calls. We build our own image from source, PJSIP only.

## Alternatives
- **FreeSWITCH, Kamailio, OpenSIPS:** also C SIP parsers, so no reduction in parser risk; Kamailio/OpenSIPS need a separate media server.
- **Asterisk with static config + reload:** every allow‑list change needs a reload.

## Consequences
- Asterisk's realtime schema comes from its own alembic scripts; we run them in a `dbmigrate` service and never hand‑edit those tables.
- Asterisk's migrations use Postgres ENUMs, which affects sqlx in the management app ([management-api §6](../Design/backend/management-api.md#6-build-gotchas)).
- Pin the 22 LTS line and rebuild on each advisory. With mutual TLS in front ([ADR-007](ADR-007-internet-facing-mutual-tls.md)), its advisory history matters much less.
