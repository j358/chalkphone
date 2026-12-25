# Backend/Api

Rust management service and admin command line, one binary: `chalkphone`. Built: admin command line, first‑login and reset links, parent sessions, phones and contacts (with Asterisk's realtime rows), allow‑lists, hotline, speed dials, share links and links, names, phone credentials, the `web` container. Still to come: parent invites, "call now", admin pages.

Design: [management-api.md](../../../Specifications/Design/backend/management-api.md) (DS-MGT-001). Decisions: [ADR-005](../../../Specifications/Decisions/ADR-005-management-app-stack.md), [ADR-014](../../../Specifications/Decisions/ADR-014-admin-managed-households.md). Migrations: [`../../Database/migrations`](../../Database/migrations), embedded at build time.

## Commands

```text
chalkphone serve                 run migrations, then serve the parents' API (and the web app, with STATIC_DIR) on LISTEN
chalkphone migrate               apply migrations and exit
chalkphone admin add <username>  create an admin login (prompts for the password)
chalkphone household list        households, numbers and parent counts (never names or emails)
chalkphone household find <number> | --email
chalkphone household add         prompts for the first parent's email; prints a first-login link and code
chalkphone household remove <id> asks for the id again, then removes everything the household owns
chalkphone parent reset          prompts for the email; prints a reset link (clears the household's names)
chalkphone parent remove         prompts for the email; never a household's last parent
```

Emails are always prompted, never passed as arguments, so they stay out of shell history and process lists.

## Settings (environment)

| Variable | Used by | Meaning |
|---|---|---|
| `DATABASE_URL` | all | Postgres URL for the `kidphone` database |
| `EMAIL_PEPPER` or `EMAIL_PEPPER_FILE` | serve, household, parent | 32 bytes as 64 hex characters (`openssl rand -hex 32`). Losing or changing it means every parent needs a new first‑login link |
| `PUBLIC_URL` | serve, household, parent | Base URL parents use, for links; `https://` turns on `Secure` cookies |
| `LISTEN` | serve | Parents' listener, default `0.0.0.0:8095` |
| `SIP_HOST` | serve | The address phones reach Asterisk on; the phone setup page writes it to phones. Unset: `PUBLIC_URL`'s host |
| `SIP_PORT` | serve | Asterisk's SIP port as phones reach it. Default 5061 in internet mode, else 5060 |
| `STATIC_DIR` | serve | The built web app (`Source/Frontend/dist`). Paths outside `/api` serve its files, falling back to `index.html`. Unset: API only. The image sets it |
| `SIP_REALM` | serve | Digest realm for md5 credentials, default `asterisk`. Never change it on a live server |
| `SIP_MODE` | serve | `lan` (default) or `internet`. At each start every account is brought into line: internet means `transport-tls` and SRTP required; lan leaves the transport to each device ([tls-and-srtp §1](../../../Specifications/Design/backend/tls-and-srtp.md#1-server-modes)) |
| `PHONE_CA_DIR` | serve | Directory with `phone-ca.crt`, `phone-ca.key` and `root.crt` from `scripts/pki.sh phone-ca`. Signs phones' certificates (`POST /api/phones/{number}/certificate`). Without `phone-ca.crt`: no signing. A phone CA that isn't self‑signed, or is the root, is refused |
| `SIP_SRTP` | serve | `yes` requires SRTP on every account in lan mode too. Default `no` |

## Quick try with curl

```bash
printf 'me@example.org\n' | chalkphone household add      # note the code
curl -X POST $PUBLIC_URL/api/first-login/<code> -H content-type:application/json -d '{"password":"at least ten chars"}'
curl -c jar -X POST $PUBLIC_URL/api/session -H content-type:application/json -d '{"email":"me@example.org","password":"at least ten chars"}'
curl -b jar -X POST $PUBLIC_URL/api/phones                # -> {"number":"7601",...}
curl -b jar -X POST $PUBLIC_URL/api/accounts/7601/credentials   # SIP username/password, shown once
```

## Tests

```bash
cargo test                                   # unit tests; database tests skip themselves
TEST_DATABASE_URL=postgres://… cargo test    # also the service tests against Postgres
```

The database must already have Asterisk's realtime tables (run the `dbmigrate` service, or Asterisk's alembic scripts from `contrib/ast-db-manage`); the tests apply the app migrations themselves and make their own households, so a shared scratch database is fine.
