# Quality: Light Spec-Driven Development

ChalkPhone follows a light version of Spec‑Driven Development ([ADR-009](../Decisions/ADR-009-light-sdd-process.md)).
## Principles

1. **The process lives in the repo.** AGENTS.md, this file, `gates.yaml` and the registries define how work is done.
2. **One source of truth per concern.** FR‑registry for requirements, DS‑registry for design, `Verifies:` for implementation, `Tests:` for verification. Plans hold milestones, not requirements.
3. **Decisions outlive their context.** ADRs for choices; DES records for dated findings.
4. **Every requirement is traceable**, from domain spec to design to code to test.
5. **Boundaries have contracts.** SIP/RTP, ARI, the DB views and the HTTP API are specified in Design.
6. **Artefacts enforce themselves.** `trace.py --check` catches broken links; nobody has to remember.
7. **Verification is independent.** Whoever wrote the code isn't its only reviewer ([review-prompts/](review-prompts/)).
8. **Measure the gap, then close it.** [TRACE.md](../TRACE.md) shows the real numbers, including zero tests today.

## The chain

```text
Requirements/domain/calling.md   **[FR-CAL-010]** Holding the phone button for 1 s ... calls back the last party
  → FR-registry.json               FR-CAL-010: architecture [PhoneClient], design [DS-PHN-004], status implemented
  → DS-registry.json               DS-PHN-004 → Design/phone-client/call-controls.md, frs [... FR-CAL-010 ...]
  → Source                          // Verifies: DS-PHN-004 (call-controls) [FR-CAL-010] (long-press redial)
  → Tests                           // Tests:    DS-PHN-004 (call-controls) [FR-CAL-010] (...)
```

## Conventions

| Element | Convention | Example |
|---|---|---|
| FR ID | `FR-XXX-NNN` | `FR-CAL-010` |
| DS ID | `DS-XXX-NNN` | `DS-PHN-004` |
| Spec files | `kebab-case.md` | `phone-device.md` |
| ADR | `ADR-NNN-kebab-case.md` | `ADR-003-g722-wideband-codec.md` |
| Dated record | `DES-YYYY-MM-DD-kebab-case.md` | `DES-2026-10-12-handset-selection.md` |

**FR domains:**

| Prefix | Domain | Spec |
|---|---|---|
| `FR-CAL` | Calling | [calling.md](../Requirements/domain/calling.md) |
| `FR-PHN` | Phone Device | [phone-device.md](../Requirements/domain/phone-device.md) |
| `FR-MGT` | Management | [management.md](../Requirements/domain/management.md) |
| `FR-SEC` | Security and Privacy | [security-and-privacy.md](../Requirements/domain/security-and-privacy.md) |
| `FR-OPS` | Operations | [operations.md](../Requirements/domain/operations.md) |

**FR status:** `specified` → `partial` → `implemented`; or `withdrawn` (prefix the title with `[WITHDRAWN]`, keep the entry). **DS status:** `stub`, `specified`, `partial`, `implemented`.

**Architecture components** (FR `architecture` field): `PhoneClient`, `Backend/Asterisk`, `Backend/Api`, `Database`, `Frontend` ([system-overview §1](../Architecture/system-overview.md#1-components)).

**Annotations** use the file's comment syntax: `//` in C, Rust and TS; `#` in shell, YAML and Python; `;` in Asterisk `.conf` and `.ini`; `--` in SQL.

```text
// Verifies: DS-PHN-004 (call-controls) [FR-CAL-010] (long-press redial)
//           ^ design ID  ^ label         ^ FR IDs      ^ free text
```

Tooling matches the IDs only; label and text are for readers.

## trace.py

```text
python Specifications/Quality/trace.py --check            # run before every commit that touches specs or annotations
python Specifications/Quality/trace.py --generate-trace   # refresh Specifications/TRACE.md
```

| Check | Fails when |
|---|---|
| **A** | A `**[FR-XXX-NNN]**` tag in a spec isn't in FR‑registry.json |
| **B** | A non‑withdrawn FR has no tag in its `domain` file |
| **C** | A DS `design` file doesn't exist, or `FR.design[]` and `DS.frs[]` disagree |
| **D** | An annotation names an unknown DS or FR |
| **E** | An `implemented` FR has no `Verifies:` or `Tests:` annotation |
| W (warn) | An annotation cites an FR that its DS doesn't list |

## Workflow

1. **Spec first.** New behaviour starts as tagged FRs in a domain spec plus registry entries (status `specified`). Use [`_template`](../Requirements/_template/domain-spec-template.md) for a new domain.
2. **Decide.** A choice with real alternatives gets an ADR before code.
3. **Design.** Add or extend a DS item and its design doc. No language‑specific code in design docs.
4. **Build.** Annotate the code with `Verifies:`; add tests with `Tests:` at the lowest tier that can prove the behaviour.
5. **Flip status** to `implemented` only when check E passes for it.
6. **Check and regenerate:** `trace.py --check`, then `--generate-trace`.

**Human approval:** changes to `Specifications/` (including ADRs) and to `AGENTS.md` need the owner's review before merge. Agent review alone isn't enough for spec and process changes.

## Test tiers

| Tier | Where | Proves |
|---|---|---|
| Unit | Host‑side tests of pure firmware modules (`sip_msg`, `digest`, `g722`, `agc`, `jitter`, `rate_convert`); Rust service tests | What code computes |
| Integration | Compose stack + scripted SIP clients against seeded DB rows | Dialplan and allow‑list wiring |
| System | Real phone + Linphone through Asterisk (checked by hand) | The user‑visible behaviour |

There are no automated tests yet. TRACE.md's gap list says so.
