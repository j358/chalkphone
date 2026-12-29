# Operations (DS-OPS-001)

> **Realises:** [FR-OPS-001 to FR-OPS-005](../../Requirements/domain/operations.md)
>
> **Status:** partial. Backups and the restore drill run on a test server, from scripts kept with the deploy configuration (outside this repo); no off‑server copy yet. The registration alert is built and passes the internet‑mode end‑to‑end test (§3). Provisioning (§2) isn't.

## 1. Backups

| | |
|---|---|
| What | The whole database (app schema and Asterisk realtime tables) and the cluster's roles without passwords (`pg_dumpall --roles-only --no-role-passwords`). The email pepper file is kept with it, apart from the dumps |
| When | Nightly, from a systemd timer or cron on the host |
| Where | Off the server's disk: another machine on a LAN‑only server, object storage for an internet‑facing one |
| Retention | 14 nightly ([FR-OPS-001](../../Requirements/domain/operations.md#1-backups)) |

**Restore test** ([FR-OPS-002](../../Requirements/domain/operations.md#1-backups)): restore into a fresh Postgres container, point a scratch Asterisk at it, register a softphone, place a call. This doubles as the rehearsal for moving a server.

**Roles:** roles belong to the Postgres server, not the database, so a plain `pg_dump` lacks `chalkphone_dialplan`. The migration that made it is marked as run in the restored data, so it won't run again. The web service therefore makes the role and its grants at every start if they are missing, then sets its password. A database restored without roles still works.

## 2. Rebuild

**One provisioning script** (cloud‑init; [FR-OPS-003](../../Requirements/domain/operations.md#2-rebuild)) takes a bare Debian image to a running stack: Docker, the compose files, `.env` from a secret, the Let's Encrypt DNS‑01 timer, fail2ban, unattended upgrades.

**Secrets restored with the data:** a rebuild that restores a database must also restore its email pepper ([account-data-protection §2](account-data-protection.md#2-email-lookup-hash)) and keep the SIP digest realm; cloud‑init generates either only for a brand‑new server.

**Images:** the server never builds. `.github/workflows/images.yml` builds `chalkphone-web`, `chalkphone-asterisk` and `chalkphone-dbmigrate` for amd64 and arm64 on GitHub's runners for every push to `main` that touches them and publishes them, public, to `ghcr.io` with the commit's short SHA as the tag and a signed build provenance attestation. A pull request from this repository also publishes short‑lived test images tagged `pr-<number>-<short head SHA>`, so a test server can run it before it merges; `images-cleanup.yml` deletes them when the pull request closes, and any older than 7 days. A fork's pull request builds without publishing. A server pulls the tag set in `IMAGE_TAG`, so provisioning brings up the whole stack from a bare image ([FR-OPS-003](../../Requirements/domain/operations.md#2-rebuild)), and a 1 GB server, which can't compile Rust, needs no build host.

**Host moves** ([FR-OPS-004](../../Requirements/domain/operations.md#2-rebuild)): devices know the server by hostname, so a move is restore + DNS change. Phones get the server's hostname at setup ([FR-PHN-018](../../Requirements/domain/phone-device.md#6-connectivity)); one that still has an IP compiled in needs setting up again.

## 3. Monitoring

**Registration alert** ([FR-OPS-005](../../Requirements/domain/operations.md#3-monitoring)): Asterisk keeps registrations in `ps_contacts` (realtime, like accounts), and the web service watches them (`monitor.rs`).
- A phone that was registered and has had no live registration for `ALERT_AFTER_SECONDS` (default 300) is reported once; a second message says when it's back. Turned‑off phones and phones not seen registered since the service started aren't reported.
- Each message is one plain‑text line POSTed to `ALERT_URL` (an ntfy topic or any webhook; `ALERT_TOKEN` as a bearer token if needed), naming the phone's number only ([ADR-012](../../Decisions/ADR-012-minimal-account-data.md)). It's always logged too.
- Timing: phones register for 5 minutes and the server caps any registration at 10, so a phone that goes quiet is reported within about `ALERT_AFTER_SECONDS` + 6 minutes, 11 by default.
- The channel and its address are deploy config. On a burstable cloud host, also watch its CPU credit.
