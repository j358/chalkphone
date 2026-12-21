# System Overview

> **Related:** [deployment.md](deployment.md), [hardware/](hardware/)

ChalkPhone is a closed telephone network for kids: small Wi‑Fi phones with a retro USB handset, a SIP server (self‑hosted, or a shared hosted one), and a web app where parents decide who each phone may call. One server holds many households; households link accounts by mutual consent ([ADR-011](../Decisions/ADR-011-one-network-per-server.md)).

## 1. Components

These are the names used in each FR's `architecture` field.

| Component | Source | Scope |
|---|---|---|
| **PhoneClient** | [`Source/PhoneClient`](../../Source/PhoneClient) | ESP32‑S3 firmware: USB handset audio and buttons, keypad, status light, SIP user agent, RTP and codecs |
| **Backend/Asterisk** | [`Source/Backend/Asterisk`](../../Source/Backend/Asterisk) | Asterisk 22 LTS: SIP registrar and call routing (dialplan), allow‑list enforcement at call time, ARI for "call now" |
| **Backend/Api** | [`Source/Backend/Api`](../../Source/Backend/Api) | Rust management service: parent and admin auth, admin command line and pages, households, phones, contacts, links, allow‑lists, encrypted names; writes Asterisk's account rows; places calls through ARI; signs device certificates; serves the Frontend |
| **Database** | [`Source/Database`](../../Source/Database) | PostgreSQL 16: the app schema and Asterisk's PJSIP realtime tables |
| **Frontend** | [`Source/Frontend`](../../Source/Frontend) | Vite + React + shadcn/ui SPA, built to static files that Backend/Api serves; also sets up phones over Web Serial |

Off‑the‑shelf SIP devices take part too: parents use a SIP app (Linphone, Groundwire) as a **contact**.

## 2. Context

```
 ┌───────────────────┐   SIP + RTP (G.722)    ┌──────────────────────────────────────────────┐
 │ PhoneClient       │ ◄────────────────────► │ Backend/Asterisk                             │
 │ ESP32‑S3 + handset│                        │  registrar, dialplan, ARI (localhost)        │
 └───────────────────┘                        │        │ ODBC (realtime)        ▲ ARI REST/WS │
 ┌───────────────────┐   SIP + RTP            │        ▼                        │             │
 │ Parent SIP app    │ ◄────────────────────► │ Database (Postgres) ◄── sqlx ── Backend/Api   │
 └───────────────────┘                        │                                 │ HTTP        │
                                              └─────────────────────────────────┼─────────────┘
                                                              Parent's browser ─┘ (Frontend SPA)
```

## 3. Interfaces

| Interface | Between | Protocol | Contract |
|---|---|---|---|
| Phone signalling | PhoneClient ↔ Asterisk | SIP over UDP 5060 (LAN‑only); SIP over mutual TLS 5061 (internet‑facing) | RFC 3261 subset; digest auth; see [sip-user-agent.md](../Design/phone-client/sip-user-agent.md) |
| Call media | PhoneClient ↔ Asterisk | RTP, 20 ms packets, G.722 / PCMU / PCMA; SRTP on an internet‑facing server | [audio-pipeline.md](../Design/phone-client/audio-pipeline.md) |
| Realtime accounts | Asterisk → Database | ODBC, read‑only use of `ps_endpoints`, `ps_auths`, `ps_aors` | [data-model.md](../Design/database/data-model.md) |
| Allow‑list lookups | Asterisk → Database | `func_odbc` queries from the dialplan | [asterisk.md](../Design/backend/asterisk.md) |
| App data | Backend/Api ↔ Database | sqlx, `app` schema; writes Asterisk's realtime rows | [data-model.md](../Design/database/data-model.md) |
| Call control | Backend/Api → Asterisk | ARI (REST + WebSocket) on 127.0.0.1:8088 | [management-api.md](../Design/backend/management-api.md) |
| Management | Browser → Backend/Api | HTTPS/HTTP JSON + static SPA | [management-api.md](../Design/backend/management-api.md) |
| Administration | Operator → Backend/Api | Command line in the container; admin pages on a separate listener, loopback by default | [management-api.md §4](../Design/backend/management-api.md#4-administration) |
| Phone setup | Browser → PhoneClient | Web Serial over USB, line protocol | [device-setup.md](../Design/phone-client/device-setup.md) |

## 4. Call flows

1. **Party → phone:** the caller dials the phone's number. The dialplan checks the caller's side (`can_call`) and the phone's side (`can_receive`), then rings the phone, or plays a rejection tone ([FR-CAL-003](../Requirements/domain/calling.md#2-incoming-calls), [FR-CAL-004](../Requirements/domain/calling.md#2-incoming-calls)).
2. **Phone → party:** the phone sends typed digits as dialled. The dialplan maps 1–3 digits to a speed dial, 4–7 digits to an account number and `hotline` to the hotline party, then checks both sides ([FR-CAL-021](../Requirements/domain/calling.md#11-closed-network)) ([Calling §3](../Requirements/domain/calling.md#3-outgoing-calls)).
3. **"Call now":** Backend/Api asks ARI to ring the phone. When the kid answers, Asterisk dials the contact and bridges the two ([FR-CAL-016](../Requirements/domain/calling.md#4-call-now)).
4. **Everything else is rejected**, including any request that doesn't authenticate ([FR-SEC-002](../Requirements/domain/security-and-privacy.md#1-accounts)).

## 5. Numbering

| Number | Used for |
|---|---|
| 4–7 digits, no leading `0` | Account numbers: every phone and contact; server‑wide, never reused ([ADR-011](../Decisions/ADR-011-one-network-per-server.md)). 4 digits by default; longer only when 4‑digit numbers run short |
| 1–3 digits | Speed dials, mapped per phone |
| 8 or more digits | Nothing; refused |
| `hotline` | The phone's hotline (sent by firmware) *(TBD: or a reserved digit string)* |

Length alone separates speed dials from numbers, which works because the phone sends digits only when the kid presses the phone button, `*` or `#`. The first server's 3‑digit `1xx`/`2xx` accounts were retired when the allow‑list dialplan went live, and their devices set up again with 4‑digit accounts. Whether an account is a phone or a contact is stored in the database, not encoded in the number. Kids dial numbers by speed dial or by typing them; the allow‑list still decides.
