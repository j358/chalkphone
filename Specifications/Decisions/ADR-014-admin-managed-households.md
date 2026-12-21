# ADR-014: Households Are Created by a Server Admin; ChalkPhone Sends No Email

## Status
Accepted (2026-11-01). Amends [ADR-012](ADR-012-minimal-account-data.md) §2: there is no reset email.

## Context
The specs had no way to create the first household or parent: the API had sign‑in and parent invites, but no sign‑up. Password reset depended on outbound email (an SMTP provider still to choose). For a first, small deployment, a self‑hosted server and an early hosted service, the operator knows every family personally, and running mail adds a provider, deliverability work and another place an address is handled.

## Decision
1. **Server admins** are logins separate from parents, held by the operator. The first admin is created on the command line on the server.
2. **An admin creates each household** with its first parent, by typing the parent's sign‑in email. The server stores only its keyed hash ([ADR-012](ADR-012-minimal-account-data.md)) and returns a **single‑use first‑login link**, also shown as a code. The admin hands it over outside ChalkPhone (in person, by message). The parent opens it and sets their password, which creates the household key.
3. **Forgotten passwords** go through the admin, who issues a single‑use reset link the same way. A reset still costs the household's names ([FR-MGT-020](../Requirements/domain/management.md#6-names)).
4. **ChalkPhone sends no email.** The email address is only a sign‑in name.
5. **Further parents** still join by a parent's invite link, because only a signed‑in parent holds the household key to pass on.
6. **Admins remove households and parent logins.** They see routing data only (households, numbers, registration status, parent counts), never names or emails, which they couldn't decrypt anyway.
7. **Two admin surfaces:** a command line (`docker compose exec`) and admin web pages. The pages are served on their own listener, bound to the server itself by default, never on the parents' address.

## Alternatives

| Option | Why not |
|---|---|
| Open self sign‑up with emailed verification | Needs mail, invites abuse on a kids' service, and isn't needed until the hosted service grows |
| Username instead of email | Considered; email kept as a familiar sign‑in name (hashed, never mailed) |
| Admin command line only | Fine for bootstrap, awkward for routine work; web pages added on a separate listener |
| Admin pages on the parents' web address | Puts a privileged surface on the internet‑facing app of the hosted service |

## Consequences
- No SMTP provider, no mail templates, no deliverability work. ADR-012's "the service can't email parents" holds trivially.
- The admin is in the loop for every new household and every forgotten password. Fine for a small server; open sign‑up can be added later with its own ADR.
- An admin can lock out or delete a household but can't read its names or recover them.
- Admin pages need their own session and hardening; on a hosted server they're reached through an SSH tunnel or similar.
- Details: [management.md §1.1](../Requirements/domain/management.md#11-server-admin), [management-api.md](../Design/backend/management-api.md), [account-data-protection.md](../Design/backend/account-data-protection.md).
