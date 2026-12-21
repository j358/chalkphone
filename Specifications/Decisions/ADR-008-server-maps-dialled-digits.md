# ADR-008: The Phone Sends Digits as Typed; the Server Maps Them

## Status
Accepted (2026-10-25). Numbering amended by [ADR-011](ADR-011-one-network-per-server.md): 1–3 digits is a speed dial and 4–7 digits is another account's server‑wide number, replacing single‑digit speed dials and `1xx`/`2xx` extensions.

## Context
With a keypad, a kid can type a speed‑dial digit or a short extension. Either the phone resolves speed dials locally, or it sends the digits and the server decides.

## Decision
The phone sends **exactly the digits typed**. The server maps them: a single digit is a speed‑dial slot, 3‑digit numbers are extensions, and everything is still checked against the allow‑list.

## Consequences
- Parents manage speed dials in the web app with no device sync.
- The phone stays simple and holds no contact data.
- Allow‑list enforcement lives in one place (the dialplan), so a phone can't bypass it.
- Today's dialplan has fixed `1` → 201, `2` → 202 until the web app stores speed dials.
