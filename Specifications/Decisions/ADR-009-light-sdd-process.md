# ADR-009: A Light Version of Spec-Driven Development

## Status
Accepted (2026-10-28)

## Context
ChalkPhone is a personal project with one developer working with AI agents. Spec‑Driven Development (SDD) gives traceability from requirement to code. A full SDD toolchain (compliance clause indexes, release catalogs, PR bots, delta tools) suits a team project with regulatory obligations, not this one.

## Decision
Adopt the SDD **structure and conventions** in full, and its **tooling** lightly:

| Kept | Dropped (for now) |
|---|---|
| Requirements / Architecture / Design / Decisions layers | `compliance/` and clause checks (no regulatory standard applies) |
| `FR-registry.json` + `DS-registry.json`, `FR-XXX-NNN` / `DS-XXX-NNN` | `Releases/catalog.json`: milestones are kept outside the repo instead |
| `**[FR-ID]**` tags in domain specs | `user-stories/` |
| `// Verifies:` / `// Tests:` annotations | PR review bot, FR delta tool, backlink fixer, registry normaliser |
| One small checker (`Quality/trace.py`) with checks A–E and TRACE.md | Nightly digest |
| `gates.yaml` with honest status | |
| ADRs and DES records | |
| Human review of spec changes | |

## Consequences
- The traceability chain works from day one at low cost.
- Any dropped piece can be added when a real need appears (e.g. a release catalog once there are several shippable bundles).
- Check E makes `status: implemented` honest: it can't be claimed without an annotation.
