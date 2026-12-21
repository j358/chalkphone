# ADR-011: One Network per Server, with Consent from Both Households

## Status
Accepted (2026-10-30)

## Context
Until now the specs served one household. The aim is now an open‑source project that families can self‑host, plus a low‑cost hosted server run by the owner. A hosted server holds many households, and kids want to call friends who live in other households.

Two shapes were possible. A server could hold isolated **realms** (small phone networks with no calls between them), or it could be **one network** in which any account can reach any other once allowed.

## Decision
- **The server is the network.** There are no realms inside a server. Separate servers (for example a self‑hosted one and the hosted one) are separate networks with no route between them.
- **A household** owns its parent logins, its phones and its contacts (the parents' SIP apps).
- **Every phone and contact has a number**, assigned by the server, unique on that server and never reused: 4 digits by default, up to 7 as the server fills, never starting with `0`. Speed dials are 1 to 3 digits, so length alone tells the two apart. The number is the routing identity, and the only label the server can read ([ADR-012](ADR-012-minimal-account-data.md)).
- **Both sides consent to every call path.** Each household sets only its own accounts' side: whether its account may call the other party, and whether it may receive calls from it. A call from A to B connects only when A's side allows calling B **and** B's side allows receiving from A. Inside one household, its parents set both sides.
- **Households link by share link.** A parent makes a single‑use link that offers one of their accounts and states what that account allows. A parent in another household accepts it, picks which of their own accounts to link, and sets their side in the same step. Either household can remove the link at any time.
- **Dialling is unchanged in principle** ([ADR-008](ADR-008-server-maps-dialled-digits.md)): the phone sends digits as typed, the server maps speed dials and the hotline, and a typed 4‑ to 7‑digit number is another account's number. Every path still goes through the two‑sided check.

## Alternatives

| Option | Why not |
|---|---|
| Isolated realms per household | Blocks the main use, calling friends in other households |
| Realms as friend groups (a school class, a street) | Someone has to administer each group, and membership grants every member access to every other; per‑pair consent is finer and needs no admin |
| An open directory, anyone may call any number | Unsafe for kids; contradicts [FR-CAL-002](../Requirements/domain/calling.md#11-closed-network) |
| Federation between servers | Not needed yet; deferred |

## Consequences
- The data model gains households and links, and the allow‑list becomes per pair of accounts with each half owned by one household ([data-model.md](../Design/database/data-model.md)).
- The dialplan checks both halves: the caller's side gives busy, the callee's side the rejection tone ([asterisk.md §4](../Design/backend/asterisk.md#4-dialplan)).
- The `1xx` phone and `2xx` contact ranges give way to server‑wide numbers. The account's kind (phone or contact) comes from the database, not the number. The first server's 3‑digit accounts would read as speed dials, so they were retired with the allow‑list dialplan (amended 2026‑10‑31; was: renumbered to 4 digits later); each phone is set up again with its new account.
- Holding other families' data makes privacy law a real requirement before the hosted service opens (NZ Privacy Act 2020; COPPA if offered in the US).
- A hosted service needs the web app reachable from the internet; how it is protected is decided separately ([ADR-015](ADR-015-lan-https-front-door.md) for a LAN‑only server).
