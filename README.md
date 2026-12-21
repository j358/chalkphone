# ChalkPhone

A simple, safe phone for kids: a small ESP32‑S3 device with a retro USB‑C handset and a keypad, on a private VoIP service that parents manage from a web app. A kid can only call, and be called by, parties their parents approved; calls between families need both families' consent. One server can host many families, while storing as little about them as possible.

```
 ┌──────────────────┐   SIP / RTP (G.722)   ┌────────────────────────┐
 │ PhoneClient      │ ◄───────────────────► │ Backend/Asterisk       │ ◄─── parents' SIP apps
 │ ESP32‑S3+handset │                       │ Database (Postgres)    │
 └──────────────────┘                       │ Backend/Api + Frontend │ ◄─── parents' browsers
                                            └────────────────────────┘
```

> **ChalkPhone can't call emergency services.** It is a closed network with no route to the public phone network. Dialling 111, 911 or similar plays a warning tone and connects to no one.

## Status

Working on a LAN‑only server: the phone registers, receives and makes calls in G.722 wideband, redials, dials from its keypad, and is set up over USB from the browser. Every call is checked against both households' allow‑lists. The parent web app manages phones, contacts, allow‑lists, links between households and names. Server images are built for amd64 and arm64.

**In progress:** an internet‑facing server behind mutual TLS and SRTP ([tls-and-srtp.md](Specifications/Design/backend/tls-and-srtp.md)).

Traceability: [Specifications/TRACE.md](Specifications/TRACE.md).

## Layout

| Path | Content |
|---|---|
| [Specifications/](Specifications/) | Requirements, architecture, design, decisions, quality process (light SDD) |
| [Source/PhoneClient](Source/PhoneClient) | ESP‑IDF firmware |
| [Source/Backend](Source/Backend) | Asterisk, compose stack, scripts, Rust API |
| [Source/Database](Source/Database) | Schema notes and app migrations |
| [Source/Frontend](Source/Frontend) | Parent web app |
| [Tests/](Tests/) | Cross‑component tests (none yet) |
| [Tools/](Tools/) | Serial capture, hardware spikes |

## Working here

Read [AGENTS.md](AGENTS.md). Short version: spec first, then design, then code with `Verifies:` annotations, then `python Specifications/Quality/trace.py --check`.
