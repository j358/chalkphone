# ADR-012: Minimal Account Data: Hashed Email, Encrypted Names

## Status
Accepted (2026-10-30). §2's reset email amended by [ADR-014](ADR-014-admin-managed-households.md): ChalkPhone sends no email; an admin issues reset links.

## Context
A hosted service will be attacked, and databases leak. ChalkPhone holds data about children and about which families' kids talk to each other. The less of it is readable at rest, the less a leak discloses. Some data can't be hidden from the server: Asterisk must read numbers, allow‑lists, speed dials and SIP credentials in plaintext to route calls.

## Decision
1. **Ask for as little as possible.** A parent gives a sign‑in email and a password. Every name is optional.
2. **No readable email at rest.** The service stores only a keyed hash of the normalised address. The key (a "pepper") is kept outside the database. Sign‑in and password reset recompute the hash from the address the parent types. A reset email goes to the address typed for that request, which is then discarded.
3. **Passwords:** argon2id, as before ([FR-SEC-003](../Requirements/domain/security-and-privacy.md#1-accounts)).
4. **Names are encrypted with a household key.** The names a household gives its phones, contacts, linked accounts and parents are encrypted with a random per‑household key. Each parent login keeps its own copy of that key, wrapped with a key derived from the parent's password. The household key is unwrapped at sign‑in and held only for that session.
5. **Routing data stays readable**: numbers, household membership, links, allow‑lists, speed dials, hotlines and SIP credentials. None of it needs a name, because the phone has no display.
6. **A forgotten password costs the names, nothing else.** A reset makes a new household key. All names are lost, and every account shows its number until a parent names it again. Calls, allow‑lists, speed dials and hotlines are untouched. Names can come back by retyping them, or by reopening a share link that carried one.
7. **Share links carry names out of the server's sight.** The suggested name sits in the link's `#fragment`, which browsers never send to the server.

## Alternatives

| Option | Why not |
|---|---|
| Plain email column | Readable in any leak |
| Slow hash of the email salted per realm | Needs the parent to name a realm at sign‑in; there are no realms ([ADR-011](ADR-011-one-network-per-server.md)) |
| Recovery codes that also wrap the household key | Extra friction to protect data that is cheap to retype |
| Encrypt names in the browser (WebCrypto), never on the server | Also protects against a compromised server, but more work; possible later step |
| Encrypt routing data too | Asterisk can't route without it |

## Consequences
- The service can't email parents unprompted (no newsletters, no breach notices by email). If billing is added, the payment provider holds the email; ChalkPhone keeps only the provider's customer ID.
- **A copy of the database alone** reveals numbers and which numbers are linked (the social graph, by number), but no emails and no names.
- **A full server compromise** (database, pepper and memory) exposes the emails of parents who then sign in, and the names of households with a live session. The threat model states this; browser‑side encryption would close the second part.
- Parents' SIP apps see caller numbers, not names, since Asterisk has no names to send.
- Adding a parent must hand over the household key: the invitation link carries a one‑time secret in its `#fragment` that wraps it ([account-data-protection.md](../Design/backend/account-data-protection.md)).
