# ADR-005: Management App: Rust Backend, PostgreSQL, React SPA

## Status
Accepted (2026-10-03). Built (Backend/Api, Frontend).

## Context
Parents need a web app for phones, contacts, allow‑lists, hotline, speed dials and "call now". It shares Postgres with Asterisk and must place calls through ARI.

## Decision
- **Backend:** Rust (axum + sqlx expected), owning the `app` schema and writing Asterisk's realtime rows.
- **Frontend:** Vite + React + shadcn/ui, built as a static SPA that the Rust service serves.
- **One container:** a binary plus static files. Node only at build time.

## Consequences
- This stack has worked well for the owner before.
- Small runtime footprint next to Asterisk on a 2 GB host.
- Crate choices (sessions, ARI client) are confirmed in ([management-api.md](../Design/backend/management-api.md)).
- Source split: `Source/Backend/Api` (Rust), `Source/Frontend` (SPA), `Source/Database` (migrations).
