# ADR-006: A LAN‑Only Server First

## Status
Accepted (2026-10-03). Internet‑facing servers follow [ADR-007](ADR-007-internet-facing-mutual-tls.md).

## Context
The first server serves one household, whose phones and parents are all on its home network. It needs a host for Asterisk, Postgres and the web app.

## Decision
Run the server as its own compose project on an existing Docker host on the home LAN, reachable **only on the LAN**. Nothing is forwarded to it from the internet (exceptions for the web app's certificate: [ADR-015](ADR-015-lan-https-front-door.md)).

## Consequences
- No new machine needed; about 0.5 GB of RAM.
- Plain SIP on UDP/TCP 5060 is acceptable because the router is the boundary ([FR-SEC-006](../Requirements/domain/security-and-privacy.md#2-exposure)).
- Phones away from home can't reach it; that needs an internet‑facing server ([ADR-007](ADR-007-internet-facing-mutual-tls.md)).
- The same compose file runs both shapes ([deployment.md](../Architecture/deployment.md)).
