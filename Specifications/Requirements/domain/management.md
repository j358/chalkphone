# Management

> **Related:** [Calling](calling.md), [Security and Privacy](security-and-privacy.md), [Phone Device](phone-device.md)
>
> **Decision basis:** [ADR-005 Management app stack](../../Decisions/ADR-005-management-app-stack.md), [ADR-011 One network per server](../../Decisions/ADR-011-one-network-per-server.md), [ADR-012 Minimal account data](../../Decisions/ADR-012-minimal-account-data.md), [ADR-014 Admin‑managed households](../../Decisions/ADR-014-admin-managed-households.md)

This specification defines what a parent can do in the ChalkPhone web app. It is the authoritative reference for the management API (Backend/Api), the web UI (Frontend) and the app's data model (Database). One server holds many households; households link their accounts to each other by mutual consent ([ADR-011](../../Decisions/ADR-011-one-network-per-server.md)).

---

## 1. Sign-in

**[FR-MGT-001]** A parent signs in with an email address and a password. Every page and API call except sign‑in, opening a first‑login or reset link, and opening a share link requires a signed‑in parent. There is no self sign‑up: a server admin creates each household's first parent login ([§1.1](#11-server-admin)). A password has at least 10 characters. A sign‑in ends after 12 h without use, and whenever the server restarts.

**[FR-MGT-002]** A parent can add another parent or guardian login to their household.

**[FR-MGT-021]** A parent who has forgotten their password asks a server admin, who issues a single‑use reset link for that parent's sign‑in email. The parent sets a new password through it. The link expires after 24 h. ChalkPhone sends no email.

**[FR-MGT-027]** A signed‑in parent can change their password by typing the current one and the new one twice. The household's names are kept. The parent's other sign‑ins end; this one continues.

**[FR-MGT-028]** A signed‑in parent can change their sign‑in email by typing their password and the new address twice. The new address must not already sign in to this server. The parent's other sign‑ins end; this one continues. ChalkPhone can't show the current address, since it keeps only a keyed hash of it ([FR-SEC-015](security-and-privacy.md#5-personal-data)), and sends no email to either address.

### 1.1 Server admin

**[FR-MGT-025]** Server admins have their own logins, separate from parents'. The first admin is created on the command line on the server. Every admin function is available both on the command line and in admin web pages.

**[FR-MGT-022]** An admin creates a household with its first parent by typing the parent's sign‑in email. The server returns a single‑use first‑login link, also shown as a code to type, which the admin hands over outside ChalkPhone. The parent opens it and sets their password. The link expires after 72 h.

**[FR-MGT-023]** An admin can remove a household. Its parents can no longer sign in, and its phones and contacts stop registering and calling within 5 s and leave every allow‑list and link, including other households'. Their numbers are never reused.

**[FR-MGT-024]** An admin can remove a parent login, unless it is the household's last one.

**[FR-MGT-026]** An admin sees only routing data: households, their account numbers, kinds and registration status, and how many parents each has. An admin never sees a name or an email address, and finds a household by its number or by typing a parent's email.

---

## 2. Phones, contacts and numbers

**[FR-MGT-012]** Every phone and contact has a number assigned by the server, unique on that server and never reused. Numbers have 4 digits and never start with `0`. When 4‑digit numbers run short, the server assigns longer ones, up to 7 digits. The web app shows an account's number wherever the household has not named it.

**[FR-MGT-003]** A parent can add, name and remove phones. Adding a phone assigns its number and generates its SIP password.

**[FR-MGT-004]** A parent can add, name and remove contacts. Adding a contact assigns its number and generates its SIP password.

**[FR-MGT-005]** Removing a phone or contact stops it registering and calling within 5 s, and removes it from every allow‑list and link, including other households'.

**[FR-MGT-006]** A parent can set up a contact's softphone app from the web app, by scanning a QR code or opening a link on the mobile. On an internet‑facing server this sets up the WireGuard tunnel first, then the softphone ([ADR-017](../../Decisions/ADR-017-contacts-apps-over-wireguard.md)) *(partial: `scripts/provision.sh` does the LAN case from the command line today)*.

---

## 3. Allow-lists, hotline and speed dials

**[FR-MGT-007]** For each of their accounts and each party it is linked with, a parent sets `can_call` and `can_receive` independently. A parent sets only their own household's side ([Calling §1.1](calling.md#11-closed-network)).

**[FR-MGT-008]** Allow‑list changes take effect on the next call, with no restart of any service.

**[FR-MGT-009]** A parent sets each phone's hotline to one of the parties that phone may call.

**[FR-MGT-010]** A parent assigns speed dials of 1 to 3 digits for each phone, each to a party that phone may call. Emergency numbers ([Calling §3.2](calling.md#32-emergency-numbers)) can't be assigned. A phone can have up to 20 speed dials.

---

## 4. "Call now"

**[FR-MGT-011]** On a phone's page, a parent can start a "call now" between that phone and one of its contacts (behaviour in [Calling §4](calling.md#4-call-now)).

---

## 5. Links between households

**[FR-MGT-013]** A parent can make a share link that offers one of their household's phones or contacts. When making it, the parent sets what the offered account allows: being called by, calling, or both.

**[FR-MGT-014]** A share link can be accepted once, by a parent of a different household, within 7 days of being made. After that it links nothing.

**[FR-MGT-015]** Accepting a share link links the offered account with one account of the accepting household, chosen by the accepting parent, who sets their side of the allow‑list in the same step.

**[FR-MGT-016]** A share link can carry a suggested name for the offered account. The server never receives the name. The accepting parent can keep or change it.

**[FR-MGT-017]** A parent of either household can remove a link at any time. Calls between the two accounts are then refused, and any speed dial or hotline pointing across the link is cleared.

**[FR-MGT-018]** Reopening an already accepted share link, while signed in to the household that accepted it, restores its suggested name, with no time limit. The 7‑day expiry ([FR-MGT-014](#5-links-between-households)) applies only to accepting.

---

## 6. Names

**[FR-MGT-019]** The names a household gives its phones, contacts, linked accounts and parents are shown only to that household's signed‑in parents. Another household never sees them, and no phone or SIP app receives them.

**[FR-MGT-020]** After a password reset ([FR-MGT-021](#1-sign-in)), every name the household had given is gone, and each account shows its number until a parent names it again. Allow‑lists, links, speed dials and hotlines are unchanged.

---

## 7. Deferred

- Quiet hours and call history.
- A second factor for parents' sign‑in (passkeys most likely). The app may now be public on 443 with limits on guessing ([ADR-016](../../Decisions/ADR-016-public-web-app.md), [FR-SEC-021](security-and-privacy.md#2-exposure)); a second factor is decided before other families join.
- Deleting a household's data from backups *(needed before other families join; see [Security and Privacy §6](security-and-privacy.md#6-deferred))*.
- Open self sign‑up ([ADR-014](../../Decisions/ADR-014-admin-managed-households.md)).
- Links between different servers (federation).
- Billing for the hosted service.

## 8. Cross-References

| Topic | Specification |
|---|---|
| API design | [Design/backend/management-api.md](../../Design/backend/management-api.md) |
| Data model | [Design/database/data-model.md](../../Design/database/data-model.md) |
| Web UI | [Design/frontend/web-app.md](../../Design/frontend/web-app.md) |
| Email hash, name encryption, first‑login and reset links | [Design/backend/account-data-protection.md](../../Design/backend/account-data-protection.md) |
| Password storage, SIP passwords | [Security and Privacy](security-and-privacy.md) |
| Setting up a phone | [Phone Device §7](phone-device.md#7-setup) |
