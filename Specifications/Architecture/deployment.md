# Deployment

> **Related:** [system-overview.md](system-overview.md), [ADR-006](../Decisions/ADR-006-lan-only-server.md), [ADR-007](../Decisions/ADR-007-internet-facing-mutual-tls.md)

One compose stack ([`Source/Backend/docker-compose.yml`](../../Source/Backend/docker-compose.yml)) runs every ChalkPhone server, in one of two shapes: **LAN‑only** (phones and parents on the same network as the server) or **internet‑facing** (reachable from anywhere, behind mutual TLS). Where a particular server runs, and when, is the operator's choice and isn't recorded here; host names, addresses and paths never go in the repo.

## 1. The stack

```
server, compose project kidphone
├── asterisk   network_mode: host   SIP 5060 udp/tcp (LAN‑only), TLS 5061; RTP 10000–10099/udp
│                                   ARI 127.0.0.1:8088 (local only)
├── caddy      network_mode: host   HTTPS :443, :80 redirects and ACME challenges
├── web        network_mode: host   HTTP 127.0.0.1:8095 behind Caddy; admin pages 127.0.0.1:8096
├── postgres   bridge               published on 127.0.0.1:5433 only
└── dbmigrate  one‑off              creates/upgrades Asterisk's realtime tables
```

| Setting | Value |
|---|---|
| Host | Any Linux host with Docker, amd64 or arm64 |
| Compose project | `kidphone` *(name pinned, see [ADR-010](../Decisions/ADR-010-rename-to-chalkphone.md))* |
| Resources | About 0.5 GB RAM for Asterisk, Postgres and the web app |
| Server address | What phones are set up with (`SIP_HOST` in `.env`, else `PUBLIC_URL`'s host). A hostname, so a move is a DNS change ([FR-OPS-004](../Requirements/domain/operations.md#2-rebuild)); a LAN‑only server may use a reserved LAN IP |

- **Host networking for Asterisk** puts the host's real IP in SIP messages with no Docker NAT. The web app uses host networking too, to reach ARI on loopback.
- **Images come from a registry, never built on the server:** GitHub Actions builds `chalkphone-web`, `chalkphone-asterisk` and `chalkphone-dbmigrate` for amd64 and arm64 and publishes them to `ghcr.io`, tagged with the commit's short SHA; `IMAGE_TAG` in `.env` pins one commit for all three ([operations §2](../Design/backend/operations.md#2-rebuild)).
- **The `web` service is opt‑in** (compose profile `web`, `COMPOSE_PROFILES=web` in `.env`); without it the rest of the stack runs. It reads the email pepper from `secrets/email_pepper` in the deploy directory (mode 400, owned by the container's user, uid 10001), never from `.env`.
- **Postgres on 5433**, loopback only, so it can't clash with another Postgres on the host.
- Pick ports that don't clash with the host's other services; the defaults above are 80, 443, 5060, 5061, 8095, 8096, 5433, 8088 and 10000–10099.

### 1.1 Deploying

Copy `Source/Backend` to the deploy directory on the host and run compose there:

```bash
tar -czf - --exclude=.env -C Source/Backend . | ssh <user>@<host> 'mkdir -p ~/kidphone && tar -xzf - -C ~/kidphone'
ssh <user>@<host> 'cd ~/kidphone && docker compose pull && docker compose up -d'
```

## 2. LAN-only

- **Reachability:** nothing answers from outside the LAN ([FR-SEC-006](../Requirements/domain/security-and-privacy.md#2-exposure)), except ADR-015's web front door: port 80 to Caddy while a certificate is issued, and an HTTPS port that serves only the network's own public address ([ADR-015](../Decisions/ADR-015-lan-https-front-door.md)).
- SIP on UDP and TCP 5060; the LAN boundary is the router. `SIP_TLS=yes` adds a TLS test transport on 5061.
- `SIP_EXTERNAL_ADDRESS` and `SIP_LOCAL_NET` stay empty: the host's own address is the one phones reach.

## 3. Internet-facing

```
phone (ESP32) ─┐   TLS 5061, client cert            ┌─ server (Docker)
               ├──────────────────────────────────▶ │   asterisk  host net: TLS 5061, SRTP on the RTP range/udp
parent app    ─┘   SRTP RTP range/udp               │   postgres  127.0.0.1 only
browser ─────────  HTTPS 443 ─────────────────────▶ │   caddy     443 → web app on 127.0.0.1 (ADR-016)
                                                     └─ firewall: 443/tcp, 5061/tcp, the RTP range/udp; SSH restricted
```

- **Front door:** mutual TLS on 5061, no 5060, SRTP ([ADR-007](../Decisions/ADR-007-internet-facing-mutual-tls.md), [tls-and-srtp.md](../Design/backend/tls-and-srtp.md)). An internet‑facing server shares no home network except through an isolated segment ([FR-SEC-007](../Requirements/domain/security-and-privacy.md#2-exposure), [tls-and-srtp §6](../Design/backend/tls-and-srtp.md#6-isolation-from-home-networks)).
- **Behind 1:1 NAT:** set `SIP_EXTERNAL_ADDRESS` and `SIP_LOCAL_NET` in `.env`. The entrypoint renders them into the transports' `external_signaling_address`, `external_media_address` and `local_net`; without them Asterisk advertises its private address and calls have no audio.
- **Connection reuse:** phones behind home routers can't accept inbound connections, so Asterisk sends incoming calls down the phone's own TLS connection (`rewrite_contact=yes`; the phone keeps it open).
- **RTP range** (`RTP_START`, `RTP_END`) is sized for the server: each call through Asterisk uses two RTP/RTCP port pairs, so the default 100 ports carry only about 25 calls.
- **Web app** on 443 to everyone, behind Caddy ([ADR-016](../Decisions/ADR-016-public-web-app.md), [management-api §5](../Design/backend/management-api.md#5-internet-exposure)): certificate by TLS‑ALPN‑01, so nothing listens on 80; no access log; fail2ban on the service's `auth failed` line; per‑source connection limits; a switch that closes 443 to all but the home network, by hand or automatically. Admin stays on the command line.
- **Backups** leave the host ([operations §1](../Design/backend/operations.md#1-backups)).

## 4. Capacity

| Item | Figure |
|---|---|
| Bandwidth per call | About 80 kbit/s per leg each way (G.722 + headers; SRTP adds ~5 %). About 145 MB per hour of calling through the server |
| A home's use | An hour a day is about 4–5 GB a month |
| Limits | Simultaneous calls (RTP range) and CPU on a small or burstable host (about 6,000 packets/s for 30 calls). Bandwidth isn't a limit until about 500 phones at an hour a day |
