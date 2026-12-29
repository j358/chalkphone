# Data Model (DS-MGT-002)

> **Realises:** [FR-CAL-002, FR-CAL-021](../../Requirements/domain/calling.md#11-closed-network), [FR-CAL-025, FR-CAL-028](../../Requirements/domain/calling.md#36-missed-calls), [FR-MGT-002 to FR-MGT-005, FR-MGT-007 to FR-MGT-010, FR-MGT-012 to FR-MGT-015, FR-MGT-017, FR-MGT-022 to FR-MGT-024](../../Requirements/domain/management.md)
>
> **Decision basis:** [ADR-011 One network per server](../../Decisions/ADR-011-one-network-per-server.md), [ADR-012 Minimal account data](../../Decisions/ADR-012-minimal-account-data.md), [ADR-014 Admin‑managed households](../../Decisions/ADR-014-admin-managed-households.md)
>
> **Status:** partial. Asterisk's realtime tables and the `app` schema are built.

One PostgreSQL 16 database (named `kidphone`, pinned by [ADR-010](../../Decisions/ADR-010-rename-to-chalkphone.md)) with two owners:

| Schema | Owner | Migrations |
|---|---|---|
| `public` | Asterisk | Asterisk's alembic scripts, run by the `dbmigrate` service. **Never edit by hand.** |
| `app` | Backend/Api | sqlx migrations in [`Source/Database/migrations`](../../../Source/Database) |

## 1. Asterisk realtime (`public`)

Used today, written by `scripts/account.sh` until the management app exists.

| Table | Key columns ChalkPhone sets |
|---|---|
| `ps_endpoints` | `id` = account number, `transport`, `aors`, `auth`, `context` = `kidphone`, `allow`, `callerid` (number only, never a name), NAT flags |
| `ps_auths` | `id`, `auth_type=md5`, `username`, `md5_cred`, `realm` (`scripts/account.sh` uses `userpass` with `password`) |
| `ps_aors` | `id`, `max_contacts=1`, `remove_existing=yes`, `qualify_frequency=30` |
| `ps_contacts` | Live registrations, written by Asterisk |

## 2. App schema (`app`)

Columns ending `_ct` hold names encrypted with the household key ([account-data-protection.md](../backend/account-data-protection.md)); all are nullable.

| Table | Columns | Notes |
|---|---|---|
| `households` | `id`, `created_at` | Nothing else: no name, no address |
| `parents` | `id`, `household_id`, `email_lookup` (unique), `password_hash`, `kek_salt`, `wrapped_hk`, `name_ct`, `created_at` | `password_hash`, `kek_salt`, `wrapped_hk` are NULL until first login. No plaintext email ([FR-SEC-015](../../Requirements/domain/security-and-privacy.md#5-personal-data)) |
| `numbers` | `number` (PK, text of 4–7 digits, no leading `0`), `issued_at` | Every number ever issued; never deleted, so numbers are never reused ([FR-MGT-012](../../Requirements/domain/management.md#2-phones-contacts-and-numbers)) |
| `accounts` | `number` (PK → `numbers`), `household_id`, `kind` (`phone`/`contact`), `hotline` → accounts, `enabled`, `created_at` | |
| `account_names` | `household_id`, `number`, `name_ct` | PK (`household_id`, `number`): each household's own name for any account it can see, its own or linked |
| `links` | `id`, `a_number`, `b_number`, `created_at` | One row per cross‑household pair; `a_number` < `b_number` |
| `grants` | `owner_number`, `other_number`, `can_call`, `can_receive` | PK (`owner_number`, `other_number`). One half of an allow‑list pair, editable only by the owner's household |
| `speed_dials` | `phone_number`, `code` (text of 1–3 digits), `target_number` | PK (`phone_number`, `code`); `code` may not be in `emergency_numbers` |
| `emergency_numbers` | `code` (PK) | Per server; seeded with `000`, `111`, `112`, `911`, `999` ([FR-CAL-022](../../Requirements/domain/calling.md#32-emergency-numbers)) |
| `share_links` | `token_hash`, `offered_number`, `offered_can_call`, `offered_can_receive`, `expires_at`, `accepted_by_household`, `link_id` | Token stored hashed; resolvable after acceptance only for the accepting household ([FR-MGT-018](../../Requirements/domain/management.md#5-links-between-households)) |
| `parent_invites` | `token_hash`, `household_id`, `wrapped_hk`, `expires_at` | HK wrapped with a key from the secret in the link's fragment |
| `setup_tokens` | `token_hash`, `parent_id`, `purpose` (`first_login`/`reset`), `expires_at`, `created_by_admin` | Single use; 72 h first login, 24 h reset |
| `admins` | `id`, `username` (unique), `password_hash`, `created_at` | Operator logins; no link to any household |
| `missed_calls` | `phone_number` (PK → accounts), `caller_number`, `at` | *Specified.* The latest missed caller per phone ([FR-CAL-028](../../Requirements/domain/calling.md#36-missed-calls)). Written only through `app.note_missed(phone, caller)` and `app.clear_missed(phone, party)`, SECURITY DEFINER functions the dialplan login may run. A trigger sends `pg_notify('missed', phone_number)` on every change. Rows older than 7 days are deleted; deleting either account cascades |

**Number assignment:** the server picks a random free number of the current length (starting at 4 digits) rather than the next in sequence, so numbers don't reveal how many accounts exist. When fewer than 50 % of numbers of the current length are free, it moves to the next length, up to 7, so a guessed number of any length is more likely to be unused than not. A deleted account's number stays reserved.

**Integrity:**
- Within a household every pair of its accounts may hold grants; across households a pair may hold grants only while a `links` row exists for it.
- A phone's `hotline` and every `speed_dials` target must be a party the phone has `can_call` for. Enforced in the service only, with no database trigger: the dialplan re‑checks both sides on every call, so a target that later becomes uncallable fails closed (busy).
- Deleting an account cascades to `grants`, `links`, `account_names` (every household's), `speed_dials` and hotlines pointing at it, and a trigger on `app.accounts` deletes the matching realtime rows in the same transaction, however the account was removed (directly or with its household) ([FR-MGT-005](../../Requirements/domain/management.md#2-phones-contacts-and-numbers)).
- Removing a household deletes its accounts (cascading as above), parents, `account_names`, `parent_invites`, `setup_tokens` and share links, then the household ([FR-MGT-023](../../Requirements/domain/management.md#11-server-admin)).
- Removing a link deletes both households' grants for the pair and clears speed dials and hotlines across it ([FR-MGT-017](../../Requirements/domain/management.md#5-links-between-households)). A trigger on `app.links` does this, however the link goes, and also deletes each household's name for the other side's account unless another link still shows it to them. Removing a link also deletes the share link that made it.

## 3. Dialplan views

The dialplan reads the app schema through narrow views, so the dialplan never depends on table layout:

| View | Returns |
|---|---|
| `app.v_can_call(caller, callee)` | A row when `grants(caller, callee).can_call`: the caller's side |
| `app.v_can_receive(callee, caller)` | A row when `grants(callee, caller).can_receive`: the callee's side |
| `app.v_speed_dial(phone, code, target)` | target number |
| `app.v_is_emergency(code)` | A row per emergency code |
| `app.v_hotline(phone, target)` | target number |
| `app.v_kind(number, kind)` | `phone` or `contact`, enabled accounts only |

Both grant views also require the pair to be visible (`app.v_pair_visible`: same household, or linked; both accounts enabled), so a stale cross‑household grant can never route a call.

A call needs both views to say yes ([FR-CAL-021](../../Requirements/domain/calling.md#11-closed-network)). A missing row means "no" ([FR-CAL-002](../../Requirements/domain/calling.md#11-closed-network), fail closed). The dialplan reads them as the role `chalkphone_dialplan`, which has `USAGE` on schema `app` and `SELECT` on these views only (a view reads its tables with its owner's rights). An app migration creates the role without a login; the management service sets its password from `DIALPLAN_DB_PASSWORD` and enables login ([asterisk.md §4](../backend/asterisk.md#4-dialplan)). Asterisk's realtime connection (the `ps_*` tables) stays on the owner login for now; it only reads, so it could get its own read‑only role later.
