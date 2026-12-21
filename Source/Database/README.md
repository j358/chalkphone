# Database

PostgreSQL 16, run by the `postgres` service in [`../Backend/docker-compose.yml`](../Backend/docker-compose.yml) (loopback `127.0.0.1:5433` only). DB and user are named `kidphone` ([ADR-010](../../Specifications/Decisions/ADR-010-rename-to-chalkphone.md)).

Design: [data-model.md](../../Specifications/Design/database/data-model.md) (DS-MGT-002).

| Schema | Owner | Migrations |
|---|---|---|
| `public` | Asterisk (realtime tables) | Asterisk's own alembic scripts, run by the `dbmigrate` service from the Asterisk source tree. Don't add files here for them |
| `app` | Backend/Api | [`migrations/`](migrations/) here (sqlx), embedded in the `chalkphone` binary and applied at startup or by `chalkphone migrate`. Includes the `v_*` views the dialplan reads. Never edit a migration once it's applied anywhere (sqlx checks each one's checksum): add a new one |

Backups and restore: [operations.md](../../Specifications/Design/backend/operations.md) (not running yet).
