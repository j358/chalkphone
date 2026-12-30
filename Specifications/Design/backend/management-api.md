# Management API (DS-MGT-001)

> **Realises:** [FR-MGT-001 to FR-MGT-015, FR-MGT-017, FR-MGT-019, FR-MGT-021 to FR-MGT-028](../../Requirements/domain/management.md), [FR-CAL-016, FR-CAL-017](../../Requirements/domain/calling.md#4-call-now), [FR-CAL-026, FR-CAL-028](../../Requirements/domain/calling.md#36-missed-calls), [FR-SEC-001, FR-SEC-003, FR-SEC-004, FR-SEC-012, FR-SEC-014, FR-SEC-020, FR-SEC-021](../../Requirements/domain/security-and-privacy.md), [FR-PHN-029](../../Requirements/domain/phone-device.md#7-setup)
>
> **Decision basis:** [ADR-005 Management app stack](../../Decisions/ADR-005-management-app-stack.md), [ADR-011 One network per server](../../Decisions/ADR-011-one-network-per-server.md), [ADR-012 Minimal account data](../../Decisions/ADR-012-minimal-account-data.md), [ADR-014 Admin‑managed households](../../Decisions/ADR-014-admin-managed-households.md)
>
> **Status:** partial. Built: admin command line, first login, sessions, accounts (including turning off), grants, hotline, speed dials, share links, links, names, phone credentials. To come: invites, "call now", parents' names, admin pages. Source: [`Source/Backend/Api`](../../../Source/Backend/Api).

## 1. Shape

One Rust service, one container: a binary plus the Frontend's static files. Node is used only at build time.

| Concern | Choice |
|---|---|
| HTTP | `axum` |
| Database | `sqlx` (Postgres) with runtime‑checked queries, so builds need no database. Migrations in [`Source/Database/migrations`](../../../Source/Database) are embedded in the binary and run at startup, or alone with `chalkphone migrate` |
| Sessions | A small in‑process store (no session crate), so the household key never leaves the process; the cookie holds only a random session ID, `HttpOnly`, `SameSite=Strict`, `Secure` over HTTPS. Every request re‑checks the parent row, so a removal from the command line takes effect at once. A session ends after 12 h idle ([FR-MGT-001](../../Requirements/domain/management.md#1-sign-in)) |
| Password hashing, key derivation | `argon2` (argon2id) ([FR-SEC-003](../../Requirements/domain/security-and-privacy.md#1-accounts)). Passwords need 10 to 256 characters and nothing else (no composition rules), for parents and admins alike |
| Email lookup hash, name encryption | `hmac` + `sha2`, `chacha20poly1305` (XChaCha20‑Poly1305) ([account-data-protection.md](account-data-protection.md)) |
| Outbound email | None ([ADR-014](../../Decisions/ADR-014-admin-managed-households.md)) |
| Admin command line | Subcommands of the same binary (`chalkphone admin|household|parent …`, `clap`), run with `docker compose exec web`; talks to the database directly |
| ARI | `reqwest` for REST, `tokio-tungstenite` for the event WebSocket |
| Web app files | `tower-http`'s file service, from `STATIC_DIR` (set in the image). Every path outside `/api` is a file of the built app or, failing that, its `index.html`, so the app's own routes load. Hashed files under `/assets/` are sent `immutable` for a year; everything else, `index.html` however it's reached, is sent `no-cache`, so a redeploy never leaves a page pointing at removed files. Unknown `/api` paths stay JSON 404s |

**Layering:** routes are thin. Each resolves the signed‑in parent and calls a service with injected dependencies (DB pool, ARI client, clock, random source), so behaviour is unit‑testable without HTTP.

## 2. Responsibilities

- **Owns the `app` schema:** households, parents, accounts, names, links, grants, speed dials, share links ([data-model.md](../database/data-model.md)).
- **Scopes every request to the signed‑in parent's household.** A parent can read and change only their own accounts, their own side of each grant, and their own names for linked accounts ([FR-MGT-007](../../Requirements/domain/management.md#3-allow-lists-hotline-and-speed-dials), [FR-MGT-019](../../Requirements/domain/management.md#6-names)).
- **Encrypts and decrypts names** with the session's household key, and never logs a name or an email ([account-data-protection.md](account-data-protection.md)).
- **Writes Asterisk's realtime rows** (`ps_endpoints`, `ps_auths`, `ps_aors`) in the **same transaction** as the matching `app` row, so an account exists in both or neither.
- **Generates SIP passwords** (128 random bits) and stores only their `md5` digest. The plaintext exists only in the response that hands it to a device, so phone setup and contact provisioning each issue a fresh password, which signs out the account's previous device ([FR-SEC-001](../../Requirements/domain/security-and-privacy.md#1-accounts)).
- **Removal:** deletes the realtime rows (by trigger) and relies on Asterisk's default behaviour: realtime endpoints and auths are read on every request with no cache, so the account's next REGISTER or INVITE fails authentication and calls to it find no endpoint. The stale registration in `ps_contacts` is left to expire on its own. This keeps [FR-MGT-005](../../Requirements/domain/management.md#2-phones-contacts-and-numbers) within 5 s.
- **Turning off** (a lost or stolen device) keeps the rows: the dialplan views refuse its calls both ways, and a trigger sets its AOR's `max_contacts` to 0 so Asterisk refuses its REGISTER. A parent can turn off their household's accounts; the admin, any account (`chalkphone account disable|enable`). Details: [tls-and-srtp §5](tls-and-srtp.md#5-disabling-an-account) ([FR-SEC-004](../../Requirements/domain/security-and-privacy.md#1-accounts)).
- **Notifications to phones** *(specified, [ADR-019](../../Decisions/ADR-019-server-notifies-phones-over-sip.md))*:
  - **Missed calls:** the service `LISTEN`s on `missed` and sets each changed phone's `<number>-missed@chalkphone` mailbox through ARI (`PUT /mailboxes/{name}`, 1 new message or 0). It syncs every phone's mailbox at start, and deletes missed‑call rows older than 7 days.
  - **`x-chalkphone` state:** sent through Asterisk's `PJSIPNotify` when it changes, and after each new registration in `ps_contacts`, which the service already reads for phone status. No key is in use yet.
- **"Call now"** through ARI ([asterisk §4](asterisk.md#4-dialplan)), refused with an allow‑list check first ([FR-CAL-017](../../Requirements/domain/calling.md#4-call-now)).
- **Provisioning QR codes** replace `scripts/provision.sh` ([FR-MGT-006](../../Requirements/domain/management.md#2-phones-contacts-and-numbers), [FR-SEC-012](../../Requirements/domain/security-and-privacy.md#4-provisioning-secrets)).

## 3. API surface (draft)

Accounts are addressed by number.

| Method | Path | Purpose |
|---|---|---|
| POST | `/api/session` | Sign in (email, password) |
| DELETE | `/api/session` | Sign out |
| PUT | `/api/me/password` | Change my password (`current`, `new`); rewraps the household key, ends my other sessions ([account-data-protection §3](account-data-protection.md#3-household-key)) |
| PUT | `/api/me/email` | Change my sign‑in email (`password`, `email`); `409 email_taken` if it already signs in here; ends my other sessions ([account-data-protection §2](account-data-protection.md#2-email-lookup-hash)) |
| GET | `/api/first-login/{token}` | Whether a first‑login or reset token is valid, and which kind |
| POST | `/api/first-login/{token}` | Set the password. First login creates the household key; a reset replaces it and clears the household's names |
| GET/POST | `/api/parents` | List parents; make an invite (the browser adds the secret to the link's fragment) |
| POST | `/api/invites/{token}` | Accept an invite with the fragment secret and a password |
| GET/POST | `/api/phones` | List, add phones. Each account in a list carries `registered`: an unexpired registration in `ps_contacts`, as the registration alert reads it. A phone that goes quiet stays registered until its registration runs out, up to 5 minutes; ARI's endpoint state (qualify every 30 s) would be quicker, and can replace it once the service uses ARI for "call now". A registered ChalkPhone also carries `firmware`: the version in that registration's `User-Agent: ChalkPhone/<version>` (`[0-9A-Za-z._-]{1,40}`), else null (FR-PHN-029) |
| GET/POST | `/api/contacts` | List, add contacts |
| PATCH/DELETE | `/api/accounts/{number}` | Set hotline, remove |
| PUT | `/api/accounts/{number}/enabled` | Turn off or on: `{"enabled": false}` ([tls-and-srtp §5](tls-and-srtp.md#5-disabling-an-account)) |
| PUT | `/api/accounts/{number}/grants/{other}` | Set my household's side: `can_call`, `can_receive` |
| PUT/DELETE | `/api/phones/{number}/speed-dials/{code}` | Assign or clear a 1–3 digit speed dial |
| POST | `/api/phones/{number}/call-now` | Start a call to a contact |
| POST | `/api/phones/{number}/certificate` | Sign the phone's certificate request `{"csr": base64 DER}` during setup; returns the certificate and the root the phone checks the server against (`certificate`, `root_ca`, `not_after`), and records the expiry ([tls-and-srtp §3](tls-and-srtp.md#3-pki)). The phone CA that signs it stays on the server. `409 no_ca` when the server has no phone CA |
| POST | `/api/accounts/{number}/credentials` | Issue a fresh SIP password (returned once, `no-store`) for phone setup ([device-setup.md](../phone-client/device-setup.md)) or a contact's app |
| GET | `/api/accounts/{number}/grants` | Every party the account can see, with both sides of each pair. Across a link the other side is read‑only; within the household the web app sets both sides of a call direction together ([web-app §2](../frontend/web-app.md#2-conventions)) |
| GET | `/api/phones/{number}/speed-dials` | List a phone's speed dials |
| POST | `/api/phones/{number}/certificate` | Internet‑facing servers: sign the phone's certificate request |
| POST | `/api/contacts/{number}/tunnel` | Internet‑facing servers: make the contact's WireGuard key pair, replacing any earlier one; returns the config once (`no-store`), and keeps only the public key ([wireguard.md §3](wireguard.md#3-keys)) |
| POST | `/api/contacts/{number}/tunnel/conf` | The same, answered as the file `ChalkPhone-{number}.conf` (`attachment`, `no-store`), for a form post on the mobile itself |
| GET | `/api/contacts/{number}/tunnel` | The setup page's ticks: the tunnel's address, when it was made and its latest handshake; when Linphone last fetched its settings; whether the contact is registered |
| POST | `/api/contacts/{number}/provisioning` | Make Linphone's one‑time settings link, valid 15 minutes; returns the URL for the QR code ([wireguard.md §5](wireguard.md#5-linphones-settings-link)) |
| GET | `/p/{token}` | No session: Linphone fetches its settings once; issues a fresh SIP password. 410 when used or expired |
| POST | `/api/share-links` | Offer an account and its side (`can_call`, `can_receive`; at least one). Returns the code, shown once, and when it expires (7 days) |
| GET | `/api/share-links/{token}` | What a link offers: number and directions only. Another household sees it while it's unused and unexpired; the household that accepted it can reopen it at any time ([FR-MGT-018](../../Requirements/domain/management.md#5-links-between-households)); anyone else gets 404. The offering household gets 409 `own_household` |
| POST | `/api/share-links/{token}/accept` | Link to one of my accounts and set my side, in one transaction with the offered side, and optionally name the offered account (the name from the link's fragment, kept or edited). Once only; 409 `already_linked` if the pair is already linked |
| GET/DELETE | `/api/links`, `/api/links/{id}` | My links, each from my side, with whether calls connect each way; remove a link (either household) |
| GET | `/api/sip-server` | Where phones reach Asterisk, for phone setup: `host` (`SIP_HOST`, else `PUBLIC_URL`'s host; null if neither) and `port` (`SIP_PORT`, default 5060); `tls` for internet mode; `tunnel` when contacts' apps reach the server through WireGuard |
| GET | `/api/names` | My household's names by number, decrypted with the session's key (`no-store`); `locked: true` and none when the session has no key |
| PUT/DELETE | `/api/names/{number}` | Set or clear my household's name for any account I can see (my own, or linked to one of mine). 1–40 characters, trimmed, no control characters; 409 `names_locked` without the key |

Errors: JSON `{ "error": "<code>", "message": "<text>" }`. So far: 400 `invalid_body`, `invalid_credentials`, `weak_password`, `invalid_code`, `invalid_email`, `invalid_name`, `no_direction`; 401 `unauthorized`; 404 `not_found` (also for another household's accounts, and for share links that can't be used); 409 `not_callable`, `emergency_code`, `too_many`, `email_in_use`, `last_parent`, `own_household`, `already_linked`, `names_locked`. *(TBD: complete as endpoints are added.)*

## 4. Administration

[FR-MGT-022 to FR-MGT-026](../../Requirements/domain/management.md#11-server-admin), [FR-SEC-020](../../Requirements/domain/security-and-privacy.md#2-exposure). The command line and the admin pages call the same admin service, so they can't drift.

| Command line (`chalkphone admin …`) | Admin API (admin listener) | Purpose |
|---|---|---|
| `admin add <username>` (prompts for a password) | — | Create an admin; the only way to make the first one |
| — | POST/DELETE `/admin/api/session` | Admin sign‑in and sign‑out |
| `household list` | GET `/admin/api/households` | Households: id, created, parent count, account numbers and kinds, registration status |
| `household find <number>` / `--email` (prompts) | GET `/admin/api/households?number=` / POST `/admin/api/households/find` | Find by account number, or by a typed email (hashed, never logged) |
| `household add` (prompts for the email) | POST `/admin/api/households` | Create household + first parent; prints the first‑login link and code |
| `household remove <id>` | DELETE `/admin/api/households/{id}` | Remove it and everything it owns (needs the id typed again to confirm) |
| `parent reset --email` (prompts) | POST `/admin/api/parents/reset` | Issue a reset link and code |
| `parent remove --email` (prompts) | DELETE `/admin/api/parents/{id}` | Remove a parent login; refused for a household's last parent |

- **Listener:** admin pages and `/admin/api` are served only on `ADMIN_LISTEN` (default `127.0.0.1:8096`), never on the parents' `:8095`. Reach it with an SSH tunnel; a LAN‑only server's operator may bind it to the LAN. The parents' listener answers `/admin` with 404.
- **Admins:** username + argon2id password, own session cookie and store; no household key, so admin requests can't read names.
- **Emails typed by an admin** are hashed straight away and never stored, logged or echoed back.
- **Removing a household** runs one transaction: delete its accounts (cascading as in [data-model §2](../database/data-model.md#2-app-schema-app-s3s4)) and their realtime rows, its parents, names, invites and tokens, then the household row. Numbers stay reserved.
- **Audit:** each admin action logs admin, action, household id and time; never an email or a name.

## 5. Internet exposure

[FR-SEC-021](../../Requirements/domain/security-and-privacy.md#2-exposure), [ADR-016](../../Decisions/ADR-016-public-web-app.md). The parents' app may be served to the internet on 443, behind Caddy on the same host. The service listens on loopback only; Caddy terminates TLS and forwards. What the service does itself (`guard.rs`, `http.rs`):

| Protection | Detail |
|---|---|
| Client address | The last `X-Forwarded-For` entry when the peer is loopback (Caddy), else the peer. A direct client can't choose its address; an IPv6 client counts by its /64 |
| Limits | Sign‑in and first‑login codes: 10 failures per address in 15 min, then 429 with `Retry-After` until the window ends. Sign‑in also 10 failures per account (by the email's lookup hash) in 15 min from anywhere; the right password resets the account's count. Failures from all addresses together: 100 in 15 min pause sign‑in and codes for everyone until the window ends, against guessing spread over many addresses and accounts. A wrong current password on `/api/me/password` or `/api/me/email` counts as a sign‑in failure for that address and account, and an `email_taken` answer counts as one for the address, so a signed‑in parent can't use either to guess passwords or probe addresses. Counts live in the process, so a restart clears them |
| Password checks | argon2 (about 19 MB each) runs 2 at a time; others wait up to 10 s, then 503 |
| Log for fail2ban | One plain line per event, target `auth`: `auth failed ip=<addr> what=<sign_in\|setup_code\|password_check\|email_taken>` and `auth throttled ip=<addr> what=…`, and `auth paused failures=100` once when the overall limit is reached (for the host's alert and automatic closing). Never the email ([ADR-012](../../Decisions/ADR-012-minimal-account-data.md)). The line format is an interface: deployment's fail2ban filter matches it |
| Headers on every response | `Content-Security-Policy` (only this origin; fonts and images may be `data:`; `frame-ancestors 'none'`), `Permissions-Policy` (`serial=(self)` for phone setup, every other device permission off), `X-Content-Type-Options: nosniff`, `Referrer-Policy: no-referrer`, `X-Frame-Options: DENY`, `Cross-Origin-Opener-Policy: same-origin`; `Strict-Transport-Security` when `PUBLIC_URL` is https |
| Cookie | `HttpOnly; SameSite=Strict`, `Secure` when `PUBLIC_URL` is https ([§1](#1-shape)). So everyone signs in through the https name, on the home network too (the router's NAT loopback or a hosts entry); plain http to the service's own port can't keep a session |

Share links and everything else need a signed‑in parent. Setup codes and share‑link tokens travel in URL paths, so Caddy keeps no access log.

## 6. Build gotchas

- Asterisk's migrations use Postgres ENUM types (e.g. `yesno_values`, `pjsip_auth_type_values_v2`). The service writes those columns as SQL literals (`'md5'`, `'yes'`), which Postgres coerces, so no ENUM type name appears in our code.
- App tables live in the `app` schema; sqlx's `_sqlx_migrations` table is separate from Asterisk's `alembic_version`.
- Queries are runtime‑checked (`sqlx::query`, not `query!`), so neither builds nor Docker need a database or `SQLX_OFFLINE`. The database tests cover the SQL instead.
- The image (`Source/Backend/Api/Dockerfile`, build context `Source/` so the migrations are in reach) uses `cargo-chef`, so a change to our code rebuilds only our crate. The runtime is `debian:bookworm-slim` with the one binary, running as an unprivileged user (uid 10001). `docker compose exec web chalkphone …` runs the admin command line in the same image.
