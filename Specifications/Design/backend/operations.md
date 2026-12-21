# Operations (DS-OPS-001)

> **Realises:** [FR-OPS-001 to FR-OPS-005](../../Requirements/domain/operations.md)
>
> **Status:** specified, not built.

## 1. Backups

| | |
|---|---|
| What | `pg_dump -Fc` of the whole database (app schema and Asterisk realtime tables) |
| When | Nightly, from a systemd timer or cron on the host |
| Where | Off the server's disk: another machine on a LAN‑only server, object storage for an internet‑facing one |
| Retention | 14 nightly ([FR-OPS-001](../../Requirements/domain/operations.md#1-backups)) |

**Restore test** ([FR-OPS-002](../../Requirements/domain/operations.md#1-backups)): restore into a fresh Postgres container, point a scratch Asterisk at it, register a softphone, place a call. This doubles as the rehearsal for moving a server.

## 2. Rebuild

**One provisioning script** (cloud‑init; [FR-OPS-003](../../Requirements/domain/operations.md#2-rebuild)) takes a bare Debian image to a running stack: Docker, the compose files, `.env` from a secret, the Let's Encrypt DNS‑01 timer, fail2ban, unattended upgrades.

**Secrets restored with the data:** a rebuild that restores a database must also restore its email pepper ([account-data-protection §2](account-data-protection.md#2-email-lookup-hash)) and keep the SIP digest realm; cloud‑init generates either only for a brand‑new server.

**Images:** the server never builds. `.github/workflows/images.yml` builds `chalkphone-web`, `chalkphone-asterisk` and `chalkphone-dbmigrate` for amd64 and arm64 on GitHub's runners for every push to `main` that touches them and publishes them, public, to `ghcr.io` with the commit's short SHA as the tag and a signed build provenance attestation; pull requests build without publishing. A server pulls the tag set in `IMAGE_TAG`, so provisioning brings up the whole stack from a bare image ([FR-OPS-003](../../Requirements/domain/operations.md#2-rebuild)), and a 1 GB server, which can't compile Rust, needs no build host.

**Host moves** ([FR-OPS-004](../../Requirements/domain/operations.md#2-rebuild)): devices know the server by hostname, so a move is restore + DNS change. Phones get the server's hostname at setup ([FR-PHN-018](../../Requirements/domain/phone-device.md#6-connectivity)); one that still has an IP compiled in needs setting up again.

## 3. Monitoring

**Registration alert** ([FR-OPS-005](../../Requirements/domain/operations.md#3-monitoring)): every 5 minutes, compare `pjsip show contacts` (or the `ps_contacts` view) against the previous run. A phone that was registered and has been gone for 15 minutes sends a notification *(TBD: channel; e.g. ntfy or email)*. On a burstable cloud host, also watch its CPU credit.
