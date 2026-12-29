# Backend

The server side: Asterisk plus the Rust management API, as one compose project. Postgres is defined in the same compose file; its schema notes are in [../Database](../Database/).

| Folder | Content |
|---|---|
| [Asterisk/](Asterisk/) | Dockerfile (Asterisk 22.11.0 from source, plus the `dbmigrate` target), `conf/`, entrypoint, ODBC config |
| [Api/](Api/) | Rust management service and the parent web app's server |
| [scripts/](scripts/) | `account.sh` (SIP accounts) and `provision.sh` (Linphone QR provisioning), test helpers that predate the API; `pki.sh`, the ChalkPhone CA and certificates for SIP over TLS |
| [WireGuard/](WireGuard/) | The `wireguard` service: contacts' tunnel interface and its key, peers applied from the database ([wireguard.md](../../Specifications/Design/backend/wireguard.md)) |
| `docker-compose.yml` | `postgres`, `dbmigrate`, `asterisk`, `web`, `wireguard` (internet mode, profile `wireguard`); `docker-compose.build.yml` for local builds |

Design: [asterisk.md](../../Specifications/Design/backend/asterisk.md). Deployment: [deployment.md](../../Specifications/Architecture/deployment.md).

## Deploy / update

From the repo root:

```bash
tar -czf - --exclude=.env -C Source/Backend . | ssh <user>@<host> 'mkdir -p ~/kidphone && tar -xzf - -C ~/kidphone'
ssh <user>@<host> 'cd ~/kidphone && docker compose pull && docker compose up -d'
```

The images come from GitHub's container registry, built by [`.github/workflows/images.yml`](../../.github/workflows/images.yml) on every push to `main` that touches them, and tagged with the commit's short SHA. A pull request from this repository also gets test images tagged `pr-<number>-<short head SHA>`, deleted when it closes or after 7 days: set `IMAGE_TAG` to one to try a pull request on a test server, never on a server that has to stay up. `IMAGE_TAG` in `.env` picks the commit; the server never builds. To build locally instead, from a repo checkout: set `IMAGE_REPO=local` in `.env` (so the build can't shadow a registry image of the same tag), then `docker compose -f docker-compose.yml -f docker-compose.build.yml build`.

The compose project, DB name and user, and the `~/kidphone` path stay `kidphone` ([ADR-010](../../Specifications/Decisions/ADR-010-rename-to-chalkphone.md)). Host names, users and paths never go in the repo.

First time only, on the server (`.env` is never copied or committed):

```bash
cd ~/kidphone && umask 077 && { echo "DB_PASSWORD=$(openssl rand -hex 24)"; echo "DIALPLAN_DB_PASSWORD=$(openssl rand -hex 24)"; echo "IMAGE_TAG=<short sha>"; } > .env
# optional: echo "SIP_HOST=<address phones use>" >> .env   (default: the host's first IP)
# behind 1:1 NAT only (a cloud host): set SIP_EXTERNAL_ADDRESS and SIP_LOCAL_NET, see .env.example
```

Config changes under `Asterisk/conf/` take effect with `docker compose restart asterisk`.

### SIP over TLS (`SIP_TLS`)

`SIP_TLS=yes` adds a TLS transport on 5061 with a self‑signed certificate: a test, phones must accept any certificate. `SIP_TLS=mutual` is the internet‑facing front door ([tls-and-srtp.md](../../Specifications/Design/backend/tls-and-srtp.md)): only devices with a certificate from the phone CA get past the handshake. For `mutual`, make the CAs and Asterisk's files with `scripts/pki.sh` (the root's passphrase never goes on the server, [FR-SEC-013](../../Specifications/Requirements/domain/security-and-privacy.md#4-provisioning-secrets)):

```bash
scripts/pki.sh root     pki/root                    # once; passphrase in the password manager, never on the server
scripts/pki.sh issuing  pki/root pki/issuing         # signs the server's certificate only
scripts/pki.sh server   pki/issuing pki/server <sip-host-name-or-ip>...
scripts/pki.sh phone-ca secrets/phone-ca pki/root    # signs phones' certificates; replace it to revoke every phone
scripts/pki.sh asterisk pki/issuing pki/server secrets/phone-ca tls   # copy tls/ to ~/kidphone/tls on the server
scripts/pki.sh device   secrets/phone-ca pki/dev <cn>   # bench clients only; phones send a CSR
```

`entrypoint.sh` is built into the image, so a new TLS mode needs an `IMAGE_TAG` that includes it; after that, changing `SIP_TLS` in `.env` takes `docker compose up -d asterisk` (a plain restart keeps the old environment). UDP and TCP 5060 stay open in both modes for now. An endpoint uses TLS only once its `transport` is `transport-tls`.

An older `.env` without `DIALPLAN_DB_PASSWORD`: add it the same way, or Asterisk won't start.

## Accounts and calls

Accounts come from the management service ([Api](Api/)): phones and contacts get 4‑ to 7‑digit numbers, and every call is checked against both households' allow‑lists ([asterisk.md §4](../../Specifications/Design/backend/asterisk.md#4-dialplan)). The dialplan reads them through a read‑only login that the service enables, so run `chalkphone migrate` (or `serve`) with `DIALPLAN_DB_PASSWORD` set before the first call. Until then every call gets congestion.

### The management service (`web`)

Its image ([Api/Dockerfile](Api/Dockerfile)) comes from the registry with the others, at the same `IMAGE_TAG`.

First time on the server, then turn the service on:

```bash
cd ~/kidphone
mkdir -p secrets && (umask 077; openssl rand -hex 32 > secrets/email_pepper)   # or restore the existing one
sudo chown 10001 secrets/email_pepper && sudo chmod 400 secrets/email_pepper
# .env: COMPOSE_PROFILES=web, PUBLIC_URL=https://<name>
docker compose up -d web
docker compose exec web chalkphone admin add <username>     # the first admin
docker compose exec web chalkphone household add            # prompts for the parent's email
```

**Keep a copy of `secrets/email_pepper` offline** and restore it with the database: a new pepper matches no parent.

`scripts/account.sh` still makes bare SIP accounts, useful only to test registration: they have no household or allow‑list, so the dialplan refuses every call to and from them. Old 3‑digit `1xx`/`2xx` accounts are retired (delete them; set each device up again with an account from the service).

### Linphone via QR code

```bash
scripts/provision.sh make 201 202     # one XML + QR code per account (provisioning/qr/<ext>.png)
scripts/provision.sh serve 30         # serve on http://<SIP_HOST>:8095 for 30 minutes
scripts/provision.sh clean            # delete everything once the apps are set up
```

In Linphone: account assistant → "Scan QR code", or "Fetch remote configuration" with the URL `make` printed. **The XML holds the SIP password in plain text**: the file name is random, the folder can't be listed, the server runs only for the time given, and `transient_provisioning` stops Linphone re‑downloading it. Port 8095 is the management app's future port; don't run `serve` once the app exists. **QR images contain the password; never commit them** (`provisioning/` is gitignored).

## Debugging

See [asterisk.md §6](../../Specifications/Design/backend/asterisk.md#6-debugging).
