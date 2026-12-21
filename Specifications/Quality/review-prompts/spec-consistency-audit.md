# Specification Consistency Audit

Run this across the specs before building against them, to catch problems while they're still cheap to fix.

## Steps

1. Read every domain spec in `Specifications/Requirements/domain/`, the ADRs in `Specifications/Decisions/` and the hardware facts in `Specifications/Architecture/hardware/`.
2. Look for:
   - **Contradictions** within one spec, or between two specs or a spec and an ADR.
   - **Ambiguity**: a requirement that two people could build differently ("quickly", "recent", an unbounded retry).
   - **Infeasibility**: a requirement the hardware or chosen stack can't meet.
   - **Gaps**: behaviour one spec relies on that no spec defines.
   - **Stale tags**: an FR whose registry `status` disagrees with what its design doc says is built.

## Output

| # | Kind | File | Other file | Description | Severity |
|---|---|---|---|---|---|
| 1 | Contradiction | calling.md | phone-device.md | Ring timeout differs between the two | High |
| 2 | Ambiguity | management.md | — | "Recently called" has no time bound | Medium |

**Severity:** **High** means it will be built wrong or can't be built. **Medium** means builders could reasonably diverge. **Low** is wording only.
