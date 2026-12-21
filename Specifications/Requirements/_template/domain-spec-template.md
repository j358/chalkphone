<!--
  Domain spec template. Copy to Requirements/domain/{domain}.md, fill in,
  delete what doesn't apply. trace.py skips this folder.

  CHECKLIST
  1. Readable cold. Title, Related block, then one orientation paragraph:
     what this covers and who relies on it. Nothing comes before them.
  2. Right layer. State observable behaviour ("the phone rings"). Mechanism
     ("drive the earpiece at 425 Hz") goes in Design; "because..." goes in
     an ADR. Link instead of restating.
  3. One tagged claim per FR. **[FR-XXX-NNN]** before each normative
     sentence, active voice, one constraint per tag. Untagged text is
     commentary.
  4. Measurable. Numbers carry units and limits. No "quickly", "reasonable",
     "rarely".
  5. Cross-cuts covered. For each concern that applies (offline, power loss,
     reboot mid-call, handset unplugged), state the behaviour or link the
     spec that owns it. Silence is the defect.
  6. Links inline, where the dependency bites. Headings form anchors, so
     grep for old anchors before renaming one.
  7. Unknowns stay visible: a placeholder value plus *(TBD: reason)* inline,
     so `grep -n TBD Specifications/Requirements/domain/` finds them all.

  Then register each FR in FR-registry.json and run
  `python Specifications/Quality/trace.py --check`.
-->

# {Domain Name}

> **Related:** [{Sibling}]({sibling}.md)
>
> **Decision basis:** [ADR-NNN {Title}](../../Decisions/ADR-NNN-{slug}.md) *(only when an ADR motivates this spec)*

This specification defines {what the domain covers}. It is the authoritative reference for {who relies on it: firmware, dialplan, API, web app, operator}.

---

## 1. {Area}

**[FR-XXX-NNN]** {Observable behaviour, one claim, with units and limits.}

**[FR-XXX-NNN]** {Edge case: what happens when the input is missing, late or invalid.}

| Element | Meaning |
|---|---|
| **{Term}** | {Plain-language definition} |

---

## 2. {Area}

**[FR-XXX-NNN]** {Statement.} The value is {N} {units} *(TBD: reason)*.

{Deferral, when another spec owns a cross-cut: "Behaviour while offline is defined in [{Sibling} §n]({sibling}.md#n-heading)."}

---

## 3. Cross-References

| Topic | Specification |
|---|---|
| {Sibling topic} | [{Sibling}]({sibling}.md) |
| {Design} | [{Design doc}](../../Design/{component}/{doc}.md) |
| {Decision} | [ADR-NNN {Title}](../../Decisions/ADR-NNN-{slug}.md) |
