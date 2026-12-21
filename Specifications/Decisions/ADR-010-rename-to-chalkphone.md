# ADR-010: Rename KidPhone to ChalkPhone; Pin Persisted Identifiers

## Status
Accepted (2026-10-28)

## Context
The project started as **KidPhone** (no git history) and is formalised here as **ChalkPhone**. The owner asked for ChalkPhone everywhere. Some `kidphone` names are not just code, though; they are bound to state that already exists:

| Identifier | Bound to |
|---|---|
| Compose project `name: kidphone` | Volume names `kidphone_pgdata`, `kidphone_asterisk-data`, `kidphone_asterisk-logs` on the live host |
| Postgres DB and user `kidphone` | Fixed when `pgdata` was first initialised; `POSTGRES_DB/USER` are ignored afterwards |
| Dialplan context `kidphone` | The `context` column of every existing `ps_endpoints` row |
| Deploy directory `~/kidphone` | Where `.env` (the DB password) and the deployed stack live |
| NVS namespace `kidphone` | Each phone's stored redial number |

Renaming these in code would, on the next deploy, start an empty database (all SIP accounts gone, phones unable to register), or route every call to a context that doesn't exist.

## Decision
- Rename to **ChalkPhone** everywhere else: docs, firmware project and file names, Kconfig symbols (`CONFIG_CHALKPHONE_*`), log tags, SIP `User-Agent` and SDP names, Wi‑Fi hostname, Asterisk `user_agent`, image tag `chalkphone-asterisk`, ODBC DSN name.
- **Pin** the five identifiers above at `kidphone`, each with a comment pointing here.

## Consequences
- Existing deployments and devices keep working after a deploy from this repo.
- Reflashing a phone from this repo needs `menuconfig` values re‑entered only if they differed from the defaults (the Kconfig symbols were renamed; `sdkconfig` is regenerated).
- **Migration recipe**, when wanted (best done when a server moves, which restores into a fresh database anyway):
  1. `pg_dump` the old DB.
  2. Change the pinned names in compose, `odbc.ini`, `res_odbc.conf`, `extensions.conf` and the scripts.
  3. Restore into the new DB; `UPDATE ps_endpoints SET context='chalkphone'`.
  4. NVS: read the old namespace once at boot and copy it to the new one, or accept losing the redial number.
