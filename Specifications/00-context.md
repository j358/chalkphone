# ChalkPhone: Context

## Product

A simple, safe phone for kids: a small ESP32‑S3 device with a retro USB‑C handset and a keypad, connected to a private VoIP service that parents manage from a web app. The project is meant to become open source: families can run their own server, or use a low‑cost hosted one.

**Goals**
- **Safe by default:** a kid can only call, and be called by, contacts a parent approved.
- **Private:** no carrier, no data harvesting, and as little personal data as possible: no readable emails or names at rest ([ADR-012](Decisions/ADR-012-minimal-account-data.md)).
- **Kid‑friendly:** a real handset, a few buttons, nothing to get lost in.

**Users**
- **Kid:** lifts the handset, answers, presses the phone button for the hotline, types a speed dial or short number.
- **Parent:** manages their household's phones, contacts, allow‑lists, hotline and speed dials in the web app; links with other households by share link; sets up phones from the browser; calls the kid from a SIP app.
- **Operator:** runs a server and its backups: the owner for the hosted service, or a family that self‑hosts. As **server admin**, creates households and hands out first‑login and reset links ([ADR-014](Decisions/ADR-014-admin-managed-households.md)); sees numbers, never names or emails.

## Scope

| In | Out (for now) |
|---|---|
| Phone‑to‑contact calls on a closed network | The public phone network |
| Many households on one server; calls between households by mutual consent ([ADR-011](Decisions/ADR-011-one-network-per-server.md)) | Emergency services: ChalkPhone can't reach them ([Calling §3.2](Requirements/domain/calling.md#32-emergency-numbers)); calls between different servers (federation); billing; physical security of the phone (a DIY device) |
| Allow‑lists per direction, hotline, speed dial, redial, "call now" | Quiet hours, call history |
| LAN‑only servers; internet‑facing servers behind mutual TLS | Anything at home facing the internet |
| Phone setup from a desktop browser over USB ([ADR-013](Decisions/ADR-013-phone-setup-from-browser.md)); phones not yet set up can still have credentials compiled in | Wi‑Fi setup without a computer |

## Glossary

| Term | Meaning |
|---|---|
| **Household** | A family's parents, phones and contacts; the unit of ownership and of privacy |
| **Phone** | A kid's ChalkPhone device; one SIP account with a server‑wide number |
| **Contact** | A SIP app in the household, usually a parent's mobile; one SIP account with a number |
| **Number** | An account's server‑wide routing number, 4 digits (up to 7 as the server fills); shown wherever the household hasn't named it |
| **Link** | A consented connection between accounts in two households, made with a **share link** |
| **Party** | Anyone a phone may talk to: its household's contacts and phones, and linked accounts |
| **Allow‑list** | Per pair of accounts: `can_call` and `can_receive`; each household sets its own side |
| **Hotline** | The one party a phone calls with a single press and nothing typed |
| **Speed dial** | A 1‑ to 3‑digit shortcut, mapped per phone to a party |
| **Server admin** | An operator login, separate from parents', that creates and removes households and issues first‑login and reset links |
| **First‑login link** | A single‑use link (or code) an admin hands a new parent to set their password; a reset link works the same way |
| **Household key** | The per‑household key that encrypts names; unlocked by a parent's password at sign‑in |
| **"Call now"** | A parent‑started call: the phone rings, then the contact on answer |
| **LAN‑only server** | A server reachable only on its home network ([ADR-006](Decisions/ADR-006-lan-only-server.md)) |
| **Internet‑facing server** | A server reachable from anywhere, behind mutual TLS, off any home network ([ADR-007](Decisions/ADR-007-internet-facing-mutual-tls.md)) |
| **AB13X / `0B21`, `0B23`** | The two USB handset models tested; `0B23` is preferred |
| **ARI** | Asterisk REST Interface, used by the management app to place calls |

## History

Started 2026‑10‑01 as **KidPhone** (no git history). Formalised here as **ChalkPhone** on 2026‑10‑28 ([ADR-010](Decisions/ADR-010-rename-to-chalkphone.md)). Milestones and deployment plans are kept outside the repo.
