# Specifications

Organised by abstraction level, following a light Spec‑Driven Development ([Quality/README.md](Quality/README.md)).

| Folder | Question | Key files |
|---|---|---|
| [00-context.md](00-context.md) | What is this, for whom, what's in scope? | Glossary |
| [Requirements/](Requirements/) | What should it do? | `FR-registry.json`, `domain/*.md` |
| [Architecture/](Architecture/) | How is it structured? | `system-overview.md`, `deployment.md`, `hardware/` |
| [Design/](Design/) | How is it built? | `DS-registry.json`, per‑component docs |
| [Decisions/](Decisions/) | Why did we choose this? | ADRs, DES records |
| [Quality/](Quality/) | Are we building it right? | `trace.py`, `gates.yaml`, review prompts |
| [TRACE.md](TRACE.md) | How much is traced end to end? | Generated; do not edit |

Milestones and deployment details aren't kept in the repo.
